<#
.SYNOPSIS
  Teste automatizado da Fase 5 (inversão de prioridade x PIP) no Renode.

.DESCRIPTION
  Compila a aplicação da Fase 5 (MIROS_APP=5) nas duas condições exigidas
  pelo enunciado e executa cada uma por N segundos simulados:

  SEM protocolo (MIROS_PIP=0, semáforo binário simples):
    - inversão ILIMITADA: M começa com H bloqueada em todo período
    - H bloqueada por mais que a seção crítica de L (> 60 ms, ~200 ms)
    - H perde o deadline (100 ms) em todo período

  COM PIP (MIROS_PIP=1, rtos::Mutex):
    - L herda a urgência de H dentro da seção crítica
    - M nunca começa com H bloqueada (não interfere)
    - bloqueio de H limitado ao restante da seção crítica de L (<= 60 ms)
    - nenhuma perda de deadline em H, M ou L

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-phase5.ps1 -Seconds 10
#>
param(
    [int] $Seconds = 10,
    [ValidateSet('Both', 'NoPIP', 'PIP')] [string] $Mode = 'Both'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
Initialize-TestEnvironment | Out-Null

$names = 'H', 'M', 'L'
$vars = [ordered]@{}
for ($i = 0; $i -lt 3; $i++) {
    $base = 16 * $i      # struct TaskResult = 4 x uint32
    $vars["$($names[$i])jobs"] = @('result', ($base + 0))
    $vars["$($names[$i])misses"] = @('result', ($base + 4))
    $vars["$($names[$i])maxResp"] = @('result', ($base + 8))
    $vars["$($names[$i])maxLate"] = @('result', ($base + 12))
}
foreach ($v in 'pipEnabled', 'hBlockCount', 'hMaxBlockUs', 'hLastBlockUs',
               'mStartedWhileHBlocked', 'lInheritedInCs', 'minStackFree', 'Q_assertLine') {
    $vars[$v] = $v
}

$modes = if ($Mode -eq 'Both') { @('NoPIP', 'PIP') } else { @($Mode) }
$totalFail = 0
$csUs = 60000          # seção crítica de L
foreach ($m in $modes) {
    $pip = if ($m -eq 'PIP') { 1 } else { 0 }
    Write-Host "`n########## $(if ($pip) { 'COM PIP (rtos::Mutex)' } else { 'SEM protocolo (semáforo binário)' }) ##########"
    $build = Invoke-FirmwareBuild -BuildDir "build/test-phase5-$($m.ToLower())" `
                -Defines @{ MIROS_APP = 5; MIROS_PIP = $pip; MIROS_SCHED_EDF = 1; MIROS_PREEMPTIVE = 1 }
    $r = Invoke-RenodeRead -Elf $build.Elf -Vars $vars -Seconds $Seconds

    Write-Host "  tarefa  jobs  perdas  resp.máx(ms)  atraso.máx(ms)"
    foreach ($n in $names) {
        Write-Host ("  {0,-6} {1,5} {2,7} {3,13:N1} {4,15:N1}" -f $n, $r["${n}jobs"], $r["${n}misses"],
            ($r["${n}maxResp"] / 1000.0), ($r["${n}maxLate"] / 1000.0))
    }
    Write-Host ("  bloqueio de H: máx {0:N1} ms, último {1:N1} ms ({2} vezes); M começou com H bloqueada: {3}; L herdou na SC: {4}" -f `
        ($r.hMaxBlockUs / 1000.0), ($r.hLastBlockUs / 1000.0), $r.hBlockCount, $r.mStartedWhileHBlocked, $r.lInheritedInCs)

    $minJobs = $Seconds - 1
    $checks = @(
        @{ n = 'build sem warnings'; ok = ($build.Warnings -eq 0); v = "$($build.Warnings) warnings" }
        @{ n = "variante compilada (PIP=$pip)"; ok = ($r.pipEnabled -eq $pip); v = $r.pipEnabled }
    ) + (Test-NoFault $r) + @(
        @{ n = "jobs executados (>= $minJobs cada)"; ok = ($r.Hjobs -ge $minJobs -and $r.Mjobs -ge $minJobs -and $r.Ljobs -ge $minJobs); v = "H=$($r.Hjobs) M=$($r.Mjobs) L=$($r.Ljobs)" }
        @{ n = 'H disputou o recurso com L'; ok = ($r.hBlockCount -ge $minJobs); v = "$($r.hBlockCount) bloqueios" }
        @{ n = 'pilhas sem estouro'; ok = ($r.minStackFree -gt 0 -and $r.minStackFree -ne 0xFFFFFFFF); v = "menor folga=$($r.minStackFree) palavras" }
    )
    if ($pip -eq 0) {
        $checks += @(
            @{ n = 'inversão: M começa com H bloqueada'; ok = ($r.mStartedWhileHBlocked -ge $minJobs); v = "$($r.mStartedWhileHBlocked) vezes" }
            @{ n = 'bloqueio de H > seção crítica (60 ms)'; ok = ($r.hMaxBlockUs -gt $csUs); v = ('{0:N1} ms' -f ($r.hMaxBlockUs / 1000.0)) }
            @{ n = 'H perde deadline em todo período'; ok = ($r.Hmisses -ge $minJobs); v = "$($r.Hmisses) perdas" }
            @{ n = 'sem herança (semáforo binário)'; ok = ($r.lInheritedInCs -eq 0); v = $r.lInheritedInCs }
        )
    } else {
        $checks += @(
            @{ n = 'L herda a urgência de H na SC'; ok = ($r.lInheritedInCs -ge $minJobs); v = "$($r.lInheritedInCs) vezes" }
            @{ n = 'M não interfere (H nunca bloqueada)'; ok = ($r.mStartedWhileHBlocked -eq 0); v = $r.mStartedWhileHBlocked }
            @{ n = 'bloqueio de H <= seção crítica de L'; ok = ($r.hMaxBlockUs -le $csUs); v = ('{0:N1} ms <= 60 ms' -f ($r.hMaxBlockUs / 1000.0)) }
            @{ n = 'H sem perda de deadline'; ok = ($r.Hmisses -eq 0); v = "$($r.Hmisses) perdas, resp.máx $('{0:N1}' -f ($r.HmaxResp / 1000.0)) ms" }
            @{ n = 'M e L sem perda de deadline'; ok = ($r.Mmisses -eq 0 -and $r.Lmisses -eq 0); v = "M=$($r.Mmisses) L=$($r.Lmisses)" }
        )
    }
    $totalFail += (Show-TestChecks $checks -NameWidth 40)
}
exit $totalFail
