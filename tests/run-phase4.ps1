<#
.SYNOPSIS
  Teste automatizado da Fase 4 (tarefas periódicas + EDF) no Renode.

.DESCRIPTION
  Compila a aplicação da Fase 4 (MIROS_APP=4) com EDF e, para comparação,
  com RM, executa cada uma por N segundos simulados e verifica:
    EDF (U = 96,25%):
      - nenhuma perda de deadline e tempo de resposta máximo <= deadline
      - nº de jobs = duração / período de cada tarefa (ativação sem deriva)
      - utilização medida de cada tarefa = C / T (carga precisa)
      - a thread comum de fundo recebe só a CPU que sobra (~3,75%)
      - o SoftTimer (fila de temporizadores) acorda o reporter a cada 1 s
    RM (mesmo conjunto):
      - tau1 (maior prioridade) sem perdas; tau2 PERDE deadlines, como
        prevê a análise de tempo de resposta (R2 = 85 ms > 80 ms)

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-phase4.ps1 -Seconds 10
  powershell -ExecutionPolicy Bypass -File tests/run-phase4.ps1 -Policy EDF
#>
param(
    [int] $Seconds = 10,
    [ValidateSet('Both', 'EDF', 'RM')] [string] $Policy = 'Both'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
Initialize-TestEnvironment | Out-Null

# período (ms), C (µs) e utilização nominal (por mil) de cada tarefa
$tasks = @(
    @{ name = 'tau1'; T = 50;  C = 25000; U = 500 }
    @{ name = 'tau2'; T = 80;  C = 35000; U = 437.5 }
    @{ name = 'tau3'; T = 200; C = 5000;  U = 25 }
)

$vars = [ordered]@{}
for ($i = 0; $i -lt 3; $i++) {
    $base = 20 * $i      # struct TaskResult = 5 x uint32
    $vars["t${i}jobs"] = @('taskResult', ($base + 0))
    $vars["t${i}misses"] = @('taskResult', ($base + 4))
    $vars["t${i}maxResp"] = @('taskResult', ($base + 8))
    $vars["t${i}maxLate"] = @('taskResult', ($base + 12))
    $vars["t${i}cpu"] = @('taskResult', ($base + 16))
}
$vars['backgroundPermille'] = 'backgroundPermille'
$vars['idlePermille'] = 'idlePermille'
$vars['reports'] = 'reports'
$vars['reportTick'] = 'reportTick'
$vars['schedPolicyEdf'] = 'schedPolicyEdf'
$vars['minStackFree'] = 'minStackFree'
$vars['Q_assertLine'] = 'Q_assertLine'

$policies = if ($Policy -eq 'Both') { @('EDF', 'RM') } else { @($Policy) }
$totalFail = 0
foreach ($pol in $policies) {
    $edf = if ($pol -eq 'EDF') { 1 } else { 0 }
    Write-Host "`n########## Política $pol ##########"
    $build = Invoke-FirmwareBuild -BuildDir "build/test-phase4-$($pol.ToLower())" `
                -Defines @{ MIROS_APP = 4; MIROS_SCHED_EDF = $edf; MIROS_PREEMPTIVE = 1 }
    $r = Invoke-RenodeRead -Elf $build.Elf -Vars $vars -Seconds $Seconds

    Write-Host "  tarefa  jobs  perdas  resp.máx(ms)  atraso.máx(ms)  CPU(‰)"
    for ($i = 0; $i -lt 3; $i++) {
        Write-Host ("  {0,-6} {1,5} {2,7} {3,13:N1} {4,15:N1} {5,7}" -f $tasks[$i].name,
            $r["t${i}jobs"], $r["t${i}misses"], ($r["t${i}maxResp"] / 1000.0),
            ($r["t${i}maxLate"] / 1000.0), $r["t${i}cpu"])
    }
    Write-Host ("  background: {0}‰  idle: {1}‰" -f $r.backgroundPermille, $r.idlePermille)

    $checks = @(
        @{ n = 'build sem warnings'; ok = ($build.Warnings -eq 0); v = "$($build.Warnings) warnings" }
        @{ n = "política compilada = $pol"; ok = ($r.schedPolicyEdf -eq $edf); v = $r.schedPolicyEdf }
    ) + (Test-NoFault $r) + @(
        @{ n = 'SoftTimer: reporter a cada 1 s'; ok = ([math]::Abs([int64]$r.reports - $Seconds) -le 1); v = "$($r.reports) relatórios" }
        @{ n = 'pilhas sem estouro'; ok = ($r.minStackFree -gt 0 -and $r.minStackFree -ne 0xFFFFFFFF); v = "menor folga=$($r.minStackFree) palavras" }
    )

    if ($pol -eq 'EDF') {
        for ($i = 0; $i -lt 3; $i++) {
            $t = $tasks[$i]
            # Jobs concluídos até o instante t do último instantâneo do
            # reporter (tick de 10 ms). Ativações em k*T, k = 0..floor(t/T).
            # Garantia do EDF: todo job ativado até t-T já terminou
            # => concluídos em [floor(t/T), floor(t/T)+1] (sem deriva).
            $expJobs = [math]::Floor($r.reportTick * 10 / $t.T)
            $checks += @{ n = "$($t.name): jobs em [$expJobs, $($expJobs + 1)]"; ok = (([int64]$r["t${i}jobs"] -ge $expJobs) -and ([int64]$r["t${i}jobs"] -le $expJobs + 1)); v = $r["t${i}jobs"] }
            $checks += @{ n = "$($t.name): sem perda de deadline"; ok = ($r["t${i}misses"] -eq 0); v = $r["t${i}misses"] }
            $checks += @{ n = "$($t.name): resp.máx <= deadline"; ok = ($r["t${i}maxResp"] -le $t.T * 1000); v = ('{0:N1} ms <= {1} ms' -f ($r["t${i}maxResp"] / 1000.0), $t.T) }
            $tol = [math]::Max(15, $t.U * 0.1)
            $checks += @{ n = "$($t.name): CPU ~ $($t.U)‰"; ok = ([math]::Abs($r["t${i}cpu"] - $t.U) -le $tol); v = "$($r["t${i}cpu"])‰" }
        }
        $checks += @{ n = 'fundo usa a sobra (~37‰)'; ok = ($r.backgroundPermille -ge 10 -and $r.backgroundPermille -le 80); v = "$($r.backgroundPermille)‰" }
    } else {
        $checks += @{ n = 'RM: tau1 sem perdas'; ok = ($r.t0misses -eq 0); v = $r.t0misses }
        $checks += @{ n = 'RM: tau2 perde deadlines (esperado)'; ok = ($r.t1misses -gt 0); v = "$($r.t1misses) perdas, atraso máx $('{0:N1}' -f ($r.t1maxLate / 1000.0)) ms" }
    }
    $totalFail += (Show-TestChecks $checks -NameWidth 36)
}
exit $totalFail
