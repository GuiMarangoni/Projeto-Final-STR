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
    [string] $Renode = $(if ($env:RENODE) { $env:RENODE } else {
        "$env:LOCALAPPDATA\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe" }),
    [string] $ToolchainBin = "C:\msys64\ucrt64\bin",
    [string] $Python = "python"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$env:PATH = "$ToolchainBin;$env:PATH"

$bd = "build/test-trace"
Write-Host "== build ($bd, MIROS_TRACE=ON)"
cmd /c "cmake -S . -B $bd -G Ninja -DCMAKE_TOOLCHAIN_FILE=gcc-arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Debug -DMIROS_TRACE=ON -DMIROS_PREEMPTIVE=1 >nul 2>&1"
if ($LASTEXITCODE -ne 0) { throw "cmake configure falhou" }
$buildOut = cmd /c "cmake --build $bd 2>&1"
if ($LASTEXITCODE -ne 0) { $buildOut | Write-Host; throw "build falhou" }
$warnings = @($buildOut | Select-String -Pattern 'warning:')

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
$expected = 'ping', 'pong', 'worker', 'ticker', 'waiter', 'fpuA', 'fpuB'
$missing = @($expected | Where-Object { $names -notcontains $_ })
$sim = [double]$st.sim_seconds
$sysTick = if ($st.isr_ids.'15') { [int64]$st.isr_ids.'15' } else { 0 }
$apiIds = @($st.api_events.PSObject.Properties | ForEach-Object { [int]$_.Name })
$moduleOk = @($st.modules | Where-Object { $_.desc -like 'M=MiROS*' }).Count -gt 0

$checks = @(
    @{ n = 'build sem warnings';           ok = ($warnings.Count -eq 0);                   v = "$($warnings.Count) warnings" }
    @{ n = 'handshake SV';                 ok = ($st.hello.StartsWith('SV'));              v = $st.hello }
    @{ n = 'fluxo decodificado sem erro';  ok = ($null -eq $st.decode_error);             v = "$($st.packets) pacotes, $($st.bytes) bytes" }
    @{ n = 'sem OVERFLOW (sem perda)';     ok = ($st.overflows -eq 0);                     v = "$($st.overflows) overflows, $($st.dropped) perdidos" }
    @{ n = 'lista de tarefas completa';    ok = ($missing.Count -eq 0);                    v = ($names -join ',') }
    @{ n = 'módulo MiROS descrito';        ok = $moduleOk;                                 v = '' }
    @{ n = 'tempo do alvo coerente';       ok = ($sim -gt 0.5);                            v = ('{0:N2} s' -f $sim) }
    @{ n = 'SysTick ~100 Hz';              ok = ($sim -gt 0 -and [math]::Abs($sysTick / $sim - 100) -le 2); v = ('{0} ISRs ({1:N1}/s)' -f $sysTick, ($sysTick / [math]::Max($sim, 0.001))) }
    @{ n = 'trocas de contexto';           ok = ((Get-Ev 'TASK_START_EXEC') -gt 100);     v = (Get-Ev 'TASK_START_EXEC') }
    @{ n = 'ready/bloqueio registrados';   ok = ((Get-Ev 'TASK_STOP_READY') -gt 0 -and (Get-Ev 'TASK_START_READY') -gt 0); v = "stop=$(Get-Ev 'TASK_STOP_READY') start=$(Get-Ev 'TASK_START_READY')" }
    @{ n = 'API: yield/delay/wait/signal'; ok = ((@(0, 1, 2, 3) | Where-Object { $apiIds -notcontains $_ }).Count -eq 0); v = "ids=$($apiIds -join ',')" }
)
$fail = 0
foreach ($c in $checks) {
    $tag = if ($c.ok) { 'PASS' } else { $fail++; 'FAIL' }
    Write-Host ("[{0}] {1,-30} {2}" -f $tag, $c.n, $c.v)
}
Write-Host ("== {0}: {1} verificações, {2} falhas" -f $(if ($fail) { 'FALHOU' } else { 'OK' }), $checks.Count, $fail)
exit $fail
