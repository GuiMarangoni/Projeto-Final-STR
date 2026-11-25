<#
.SYNOPSIS
  Teste automatizado da Fase 2 (trace SystemView via LPUART1) no Renode.

.DESCRIPTION
  Compila o firmware com MIROS_TRACE=ON, executa no Renode com a LPUART1
  exposta na porta TCP 19111 e usa tools/sysview_capture.py como host
  SystemView (handshake + START + GET_MODULEDESC). Verifica:
    - handshake "SV" e fluxo decodificável sem erros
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
    [ValidateSet(1, 3)] [int] $App = 1,
    [string] $Python = "python"
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
$root = Initialize-TestEnvironment
$Renode = Get-RenodePath

$bd = "build/test-trace-app$App"
$build = Invoke-FirmwareBuild -BuildDir $bd -Defines @{ MIROS_APP = $App; MIROS_TRACE = 'ON'; MIROS_PREEMPTIVE = 1 }

Remove-Item "$bd/trace.json", "$bd/trace.bin" -ErrorAction SilentlyContinue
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
    & $Python -I tools/sysview_capture.py --port $Port --seconds $Seconds `
        --out "$bd/trace.bin" --json "$bd/trace.json" | Write-Host
} finally {
    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
}

if (-not (Test-Path "$bd/trace.json")) { Write-Host "== FALHOU: captura não produziu resultado"; exit 1 }
$st = Get-Content "$bd/trace.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$ev = $st.events
function Get-Ev($name) { $v = $ev.$name; if ($null -eq $v) { 0 } else { [int64]$v } }
$names = @($st.tasks.PSObject.Properties | ForEach-Object { $_.Value.name })
$expected = if ($App -eq 1) { 'ping', 'pong', 'worker', 'ticker', 'waiter', 'fpuA', 'fpuB' } else { 'producerA', 'producerB', 'consumerA', 'consumerB', 'supervisor' }
$missing = @($expected | Where-Object { $names -notcontains $_ })
$sim = [double]$st.sim_seconds
$sysTick = if ($st.isr_ids.'15') { [int64]$st.isr_ids.'15' } else { 0 }
$apiIds = @($st.api_events.PSObject.Properties | ForEach-Object { [int]$_.Name })
$moduleOk = @($st.modules | Where-Object { $_.desc -like 'M=MiROS*' }).Count -gt 0
# API esperada: app 1 usa yield(0), delay(1), wait(2), signal(3); app 3 não usa yield
$apiExpected = if ($App -eq 1) { @(0, 1, 2, 3) } else { @(1, 2, 3) }
$resNames = @($st.resources.PSObject.Properties | ForEach-Object { $_.Value })

$checks = @(
    @{ n = 'build sem warnings';           ok = ($build.Warnings -eq 0);                   v = "$($build.Warnings) warnings" }
    @{ n = 'handshake SV';                 ok = ($st.hello.StartsWith('SV'));              v = $st.hello }
    @{ n = 'fluxo decodificado sem erro';  ok = ($null -eq $st.decode_error);             v = "$($st.packets) pacotes, $($st.bytes) bytes" }
    @{ n = 'sem OVERFLOW (sem perda)';     ok = ($st.overflows -eq 0);                     v = "$($st.overflows) overflows, $($st.dropped) perdidos" }
    @{ n = 'lista de tarefas completa';    ok = ($missing.Count -eq 0);                    v = ($names -join ',') }
    @{ n = 'módulo MiROS descrito';        ok = $moduleOk;                                 v = '' }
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
exit (Show-TestChecks $checks -NameWidth 30)
