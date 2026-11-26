<#
.SYNOPSIS
  Teste automatizado da Fase 2 (trace SystemView via LPUART1) no Renode.

.DESCRIPTION
  Compila o firmware com MIROS_TRACE=ON, executa no Renode com a LPUART1
  exposta na porta TCP 19111 e usa tools/sysview_capture.py como host
  SystemView (handshake + START + GET_MODULEDESC). Verifica:
    - handshake nos dois formatos e reconexão: uma 1ª sessão curta com o
      hello "SV" (gravador UART), depois uma 2ª com o hello de 32 bytes do
      gravador IP do SystemView, passando por tools/sysview_bridge.py, que
      precisa receber a inicialização de novo
    - fluxo decodificável sem erros
    - nenhum pacote de OVERFLOW (sem perda de eventos)
    - todas as threads da aplicação na lista de tarefas
    - ISR do SysTick registrada a ~100 Hz, trocas de contexto e Idle
    - eventos de API do módulo MiROS (yield, delay, semáforos)
    - tempo do alvo (timestamps) coerente com a duração da captura

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-phase2.ps1 -Seconds 15
#>
param(
    [int] $Seconds = 15,
    [int] $Port = 19111,
    [ValidateSet(1, 3, 4, 5)] [int] $App = 1,
    [ValidateSet(0, 1)] [int] $Pip = 1,
    [string] $Python = "python"
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
$root = Initialize-TestEnvironment
$Renode = Get-RenodePath

$bd = "build/test-trace-app$App$(if ($App -eq 5) { "-pip$Pip" })"
$build = Invoke-FirmwareBuild -BuildDir $bd -Defines @{ MIROS_APP = $App; MIROS_TRACE = 'ON'; MIROS_PREEMPTIVE = 1; MIROS_PIP = $Pip }

Remove-Item "$bd/trace.json", "$bd/trace.bin", "$bd/trace-uart.json" -ErrorAction SilentlyContinue
Write-Host "== Renode (porta $Port) + captura de $Seconds s"
$renodeArgs = @('--disable-gui', '--plain', '-P', '1234', '-e',
          "`"`$binpath=@$bd/str-miros-stm32.elf; `$sysviewPort=$Port; include @str-renode.resc; start`"")
$p = Start-Process -FilePath $Renode -WorkingDirectory $root -ArgumentList $renodeArgs `
        -RedirectStandardOutput "$bd/renode-out.txt" -RedirectStandardError "$bd/renode-err.txt" -NoNewWindow -PassThru
try {
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 500
        if ((Get-Content "$bd/renode-out.txt" -ErrorAction SilentlyContinue) -match 'GDB server with all CPUs started') { break }
    }
    Write-Host "-- sessão 1: hello UART (SV), 2 s"
    & $Python -I tools/sysview_capture.py --port $Port --seconds 2 --hello uart `
        --json "$bd/trace-uart.json" | Write-Host
    # sessão 2 pela ponte (tools/sysview_bridge.py), o caminho usado com o
    # aplicativo SystemView
    $bridgePort = $Port + 1
    $bridge = Start-Process -FilePath $Python -ArgumentList '-I', 'tools/sysview_bridge.py', '--listen', $bridgePort, '--target', $Port `
        -WorkingDirectory $root -RedirectStandardOutput "$bd/bridge-out.txt" -RedirectStandardError "$bd/bridge-err.txt" -NoNewWindow -PassThru
    try {
        Start-Sleep -Seconds 1
        Write-Host "-- sessão 2 (reconexão, pela ponte na porta $bridgePort): hello IP (32 bytes), $Seconds s"
        & $Python -I tools/sysview_capture.py --port $bridgePort --seconds $Seconds --hello ip `
            --out "$bd/trace.bin" --json "$bd/trace.json" | Write-Host
    } finally {
        Stop-Process -Id $bridge.Id -Force -ErrorAction SilentlyContinue
    }
} finally {
    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
}

if (-not (Test-Path "$bd/trace.json")) { Write-Host "== FALHOU: captura não produziu resultado"; exit 1 }
$st = Get-Content "$bd/trace.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$stU = if (Test-Path "$bd/trace-uart.json") { Get-Content "$bd/trace-uart.json" -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
$ev = $st.events
function Get-Ev($name) { $v = $ev.$name; if ($null -eq $v) { 0 } else { [int64]$v } }
$names = @($st.tasks.PSObject.Properties | ForEach-Object { $_.Value.name })
$expected = switch ($App) { 1 { 'ping', 'pong', 'worker', 'ticker', 'waiter', 'fpuA', 'fpuB' } 3 { 'producerA', 'producerB', 'consumerA', 'consumerB', 'supervisor' } 4 { 'tau1', 'tau2', 'tau3', 'background', 'reporter' } 5 { 'H_high', 'M_mid', 'L_low', 'monitor' } }
$missing = @($expected | Where-Object { $names -notcontains $_ })
$sim = [double]$st.sim_seconds
$sysTick = if ($st.isr_ids.'15') { [int64]$st.isr_ids.'15' } else { 0 }
$apiIds = @($st.api_events.PSObject.Properties | ForEach-Object { [int]$_.Name })
# nomes dos eventos de API: arquivo de descrição tools/SYSVIEW_MiROS.txt
# (IDs 32 + trace::Api), carregado pelo SystemView por "O=MiROS"; nenhum
# módulo registrado (o SystemView 4.10b pedia as descrições de módulo sem parar)
$descIds = @(Get-Content (Join-Path $root 'tools/SYSVIEW_MiROS.txt') | Where-Object { $_ -match '^\s*(\d+)\s+\S' } | ForEach-Object { [int]($Matches[1]) - 32 })
$undescribed = @($apiIds | Where-Object { $descIds -notcontains $_ })
$osOk = @($st.sysdesc | Where-Object { $_ -match '(^|,)O=MiROS(,|$)' }).Count -gt 0
$moduleOk = ($osOk -and $descIds.Count -eq 11 -and $undescribed.Count -eq 0 -and @($st.modules).Count -eq 0)
# API esperada: app 1 usa yield(0), delay(1), wait(2), signal(3); app 3 não usa yield
$apiExpected = switch ($App) { 1 { @(0, 1, 2, 3) } 3 { @(1, 2, 3) } 4 { @(2, 3, 5) } 5 { if ($Pip) { @(5, 7, 8, 9, 10) } else { @(2, 3, 5, 6) } } }   # 5 = Job (PeriodicTask)
$resNames = @($st.resources.PSObject.Properties | ForEach-Object { $_.Value })

$checks = @(
    @{ n = 'build sem warnings';           ok = ($build.Warnings -eq 0);                   v = "$($build.Warnings) warnings" }
    @{ n = 'sessão 1: handshake SV';       ok = ($null -ne $stU -and $stU.hello.StartsWith('SV') -and $stU.packets -gt 0); v = $(if ($stU) { "$($stU.hello) / $($stU.packets) pacotes" } else { 'sem resultado' }) }
    @{ n = 'sessão 2: hello IP (ponte)';     ok = ($st.hello.StartsWith('SEGGER SystemView V')); v = $st.hello }
    @{ n = 'reconexão reenvia INIT';       ok = ((Get-Ev 'INIT') -ge 1);                   v = "INIT=$(Get-Ev 'INIT')" }
    @{ n = 'fluxo decodificado sem erro';  ok = ($null -eq $st.decode_error);             v = "$($st.packets) pacotes, $($st.bytes) bytes" }
    @{ n = 'sem OVERFLOW (sem perda)';     ok = ($st.overflows -eq 0);                     v = "$($st.overflows) overflows, $($st.dropped) perdidos" }
    @{ n = 'lista de tarefas completa';    ok = ($missing.Count -eq 0);                    v = ($names -join ',') }
    @{ n = 'API descrita (SYSVIEW_MiROS)'; ok = $moduleOk;                                v = "O=MiROS=$osOk, $($descIds.Count) IDs no arquivo, sem descrição: $($undescribed -join ','), módulos=$(@($st.modules).Count)" }
    @{ n = 'tempo do alvo coerente';       ok = ($sim -gt 0.5);                            v = ('{0:N2} s' -f $sim) }
    @{ n = 'SysTick ~100 Hz';              ok = ($sim -gt 0 -and [math]::Abs($sysTick / $sim - 100) -le 2); v = ('{0} ISRs ({1:N1}/s)' -f $sysTick, ($sysTick / [math]::Max($sim, 0.001))) }
    @{ n = 'trocas de contexto';           ok = ((Get-Ev 'TASK_START_EXEC') -gt 100);     v = (Get-Ev 'TASK_START_EXEC') }
    @{ n = 'ready/bloqueio registrados';   ok = ((Get-Ev 'TASK_STOP_READY') -gt 0 -and (Get-Ev 'TASK_START_READY') -gt 0); v = "stop=$(Get-Ev 'TASK_STOP_READY') start=$(Get-Ev 'TASK_START_READY')" }
    @{ n = "API: ids $($apiExpected -join ',')"; ok = (($apiExpected | Where-Object { $apiIds -notcontains $_ }).Count -eq 0); v = "ids=$($apiIds -join ',')" }
)
if ($App -eq 3) {
    $fifoNames = 'fifo.notFull', 'fifo.notEmpty', 'fifo.mutex'
    $checks += @{ n = 'semáforos da FIFO nomeados'; ok = (($fifoNames | Where-Object { $resNames -notcontains $_ }).Count -eq 0); v = ($resNames -join ',') }
}
if ($App -eq 4) {
    $missCount = if ($st.api_events.'6') { [int64]$st.api_events.'6' } else { 0 }
    $checks += @{ n = 'EDF: nenhum DEADLINE_MISS'; ok = ($missCount -eq 0); v = "$missCount eventos" }
    $jobCount = if ($st.api_events.'5') { [int64]$st.api_events.'5' } else { 0 }
    # tau1 20/s + tau2 12,5/s + tau3 5/s = 37,5 jobs por segundo
    $checks += @{ n = 'jobs periódicos ~37,5/s'; ok = ($sim -gt 0 -and [math]::Abs($jobCount / $sim - 37.5) -le 3); v = ('{0} jobs ({1:N1}/s)' -f $jobCount, ($jobCount / [math]::Max($sim, 0.001))) }
}
if ($App -eq 5) {
    function Get-Api($id) { $v = $st.api_events."$id"; if ($null -eq $v) { 0 } else { [int64]$v } }
    $periods = [math]::Max(1, [math]::Floor($sim) - 1)
    if ($Pip) {
        $checks += @{ n = 'PIP: herança registrada'; ok = ((Get-Api 9) -ge $periods); v = "inherit=$(Get-Api 9)" }
        $checks += @{ n = 'PIP: inherit/restore pareados'; ok = ([math]::Abs((Get-Api 9) - (Get-Api 10)) -le 1); v = "inherit=$(Get-Api 9) restore=$(Get-Api 10)" }
        $checks += @{ n = 'PIP: nenhum DEADLINE_MISS'; ok = ((Get-Api 6) -eq 0); v = "$(Get-Api 6) eventos" }
    } else {
        $checks += @{ n = 'sem PIP: DEADLINE_MISS de H'; ok = ((Get-Api 6) -ge $periods); v = "$(Get-Api 6) eventos" }
        $checks += @{ n = 'sem PIP: nenhuma herança'; ok = ((Get-Api 9) -eq 0 -and (Get-Api 10) -eq 0); v = "inherit=$(Get-Api 9) restore=$(Get-Api 10)" }
    }
}
exit (Show-TestChecks $checks -NameWidth 30)
