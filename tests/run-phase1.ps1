<#
.SYNOPSIS
  Teste automatizado da Fase 1 no Renode (sem placa).

.DESCRIPTION
  Compila o firmware (preemptivo ou cooperativo) em build/test-p<N>, executa
  no Renode por N segundos de tempo simulado, lê as variáveis de resultado
  (endereços obtidos do ELF com arm-none-eabi-nm) e verifica:
    - nenhuma asserção (Q_assertLine == 0) e CPU fora de handlers de falha
    - handshake ping/pong por semáforos sem erros
    - yield() cooperativo progredindo
    - ticker/waiter: um evento por sinal, waiter sempre bloqueado (passivo)
    - contexto da FPU preservado entre threads (fpuErrors == 0)
    - pilhas sem estouro (minStackFree > 0)

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-phase1.ps1 -Preemptive 1
#>
param(
    [ValidateSet(0, 1)] [int] $Preemptive = 1,
    [int] $Seconds = 5,
    [string] $Renode = $(if ($env:RENODE) { $env:RENODE } else {
        "$env:LOCALAPPDATA\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe" }),
    [string] $ToolchainBin = "C:\msys64\ucrt64\bin"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$env:PATH = "$ToolchainBin;$env:PATH"

# ---------- build ----------
$bd = "build/test-p$Preemptive"        # caminho relativo, sem espaços (Renode)
Write-Host "== build ($bd, MIROS_PREEMPTIVE=$Preemptive)"
cmd /c "cmake -S . -B $bd -G Ninja -DCMAKE_TOOLCHAIN_FILE=gcc-arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Debug -DMIROS_PREEMPTIVE=$Preemptive >nul 2>&1"
if ($LASTEXITCODE -ne 0) { throw "cmake configure falhou" }
$buildOut = cmd /c "cmake --build $bd 2>&1"
if ($LASTEXITCODE -ne 0) { $buildOut | Write-Host; throw "build falhou" }
$warnings = @($buildOut | Select-String -Pattern 'warning:')
$elf = "$bd/str-miros-stm32.elf"

# ---------- endereços das variáveis ----------
$sym = @{}
foreach ($l in (arm-none-eabi-nm $elf)) {
    if ($l -match '^([0-9a-f]{8}) [BbDd] (\S+)$') { $sym[$Matches[2]] = [Convert]::ToUInt32($Matches[1], 16) }
}
$vars = [ordered]@{
    pingCount = 'pingCount'; pongCount = 'pongCount'; handshakeErrors = 'handshakeErrors'
    yieldCount = 'yieldCount'; signals = 'signals'; events = 'events'
    waiterNotBlocked = 'waiterNotBlocked'; fpuErrors = 'fpuErrors'; minStackFree = 'minStackFree'
    fpuChecksA = @('fpuChecks', 0); fpuChecksB = @('fpuChecks', 4)
    fpuPreemptedA = @('fpuPreempted', 0); fpuPreemptedB = @('fpuPreempted', 4)
    Q_assertLine = 'Q_assertLine'
}
$resc = @('logLevel 3', "emulation RunFor `"00:00:$('{0:D2}' -f $Seconds)`"")
foreach ($k in $vars.Keys) {
    $v = $vars[$k]
    if ($v -is [array]) { $addr = $sym[$v[0]] + $v[1] } else { $addr = $sym[$v] }
    if ($null -eq $addr) { throw "símbolo não encontrado no ELF: $v" }
    $resc += "echo `"VAL $k`""
    $resc += ('sysbus ReadDoubleWord 0x{0:X8}' -f $addr)
}
$resc += 'echo "VAL PC"', 'cpu0 PC', 'quit'
Set-Content "$bd/phase1-test.resc" $resc -Encoding ascii

# ---------- execução no Renode ----------
Write-Host "== Renode: $Seconds s simulados"
$out = "$bd/renode-out.txt"
$renodeArgs = @('--disable-gui', '--plain', '--console', '-e',
          "`"`$binpath=@$elf; include @str-renode.resc; include @$bd/phase1-test.resc`"")
$p = Start-Process -FilePath $Renode -WorkingDirectory $root -ArgumentList $renodeArgs `
        -RedirectStandardOutput $out -RedirectStandardError "$bd/renode-err.txt" -NoNewWindow -PassThru
if (-not $p.WaitForExit(300000)) { $p.Kill(); throw "Renode não terminou em 300 s" }

$res = @{}; $cur = $null
foreach ($l in Get-Content $out) {
    if ($l -match '^VAL (\w+)$') { $cur = $Matches[1] }
    elseif ($cur -and $l -match '^(0x[0-9A-Fa-f]+)$') { $res[$cur] = [Convert]::ToUInt32($Matches[1].Substring(2), 16); $cur = $null }
}
if ($res.Count -lt ($vars.Count + 1)) { Get-Content $out -Tail 20 | Write-Host; throw "saída do Renode incompleta" }
$pcFunc = (arm-none-eabi-addr2line -f -C -e $elf ('0x{0:X8}' -f $res.PC) | Select-Object -First 1)

# ---------- verificações ----------
$expSignals = $Seconds * 10
# Preemptivo: período exato (±1). Cooperativo: o ticker só roda quando a
# thread atual cede a CPU e OS_delay é relativo, então a latência se acumula
# a cada período; aceita-se até 10% a menos (comportamento esperado).
$minSignals = if ($Preemptive -eq 1) { $expSignals - 1 } else { [int]($expSignals * 0.9) }
$checks = @(
    @{ n = 'build sem warnings';               ok = ($warnings.Count -eq 0);                     v = "$($warnings.Count) warnings" }
    @{ n = 'sem asserção (Q_assertLine=0)';    ok = ($res.Q_assertLine -eq 0);                   v = $res.Q_assertLine }
    @{ n = 'CPU fora de handler de falha';     ok = ($pcFunc -notmatch 'Fault|Default_Handler|Q_onAssert|threadReturnTrap'); v = $pcFunc }
    @{ n = 'handshake ping/pong progride';     ok = ($res.pingCount -gt 100);                    v = "ping=$($res.pingCount) pong=$($res.pongCount)" }
    @{ n = 'handshake |ping-pong| <= 1';       ok = ([math]::Abs([int64]$res.pingCount - $res.pongCount) -le 1); v = '' }
    @{ n = 'handshake sem erros';              ok = ($res.handshakeErrors -eq 0);                v = $res.handshakeErrors }
    @{ n = 'yield() progride';                 ok = ($res.yieldCount -gt 100);                   v = $res.yieldCount }
    @{ n = "ticker: $minSignals..$expSignals sinais"; ok = ($res.signals -ge $minSignals -and $res.signals -le $expSignals); v = $res.signals }
    @{ n = 'waiter: 1 evento por sinal';       ok = (($res.signals - $res.events) -le 1);        v = "events=$($res.events)" }
    @{ n = 'waiter bloqueado (passivo)';       ok = ($res.waiterNotBlocked -eq 0);               v = $res.waiterNotBlocked }
    @{ n = 'FPU: verificações executadas';     ok = ($res.fpuChecksA -gt 0 -and $res.fpuChecksB -gt 0); v = "A=$($res.fpuChecksA) B=$($res.fpuChecksB)" }
    @{ n = 'FPU: contexto preservado';         ok = ($res.fpuErrors -eq 0);                      v = "erros=$($res.fpuErrors) giros com tick no meio A=$($res.fpuPreemptedA) B=$($res.fpuPreemptedB)" }
    @{ n = 'pilhas sem estouro';               ok = ($res.minStackFree -gt 0 -and $res.minStackFree -ne 0xFFFFFFFF); v = "menor folga=$($res.minStackFree) palavras" }
)
if ($Preemptive -eq 1) {
    $checks += @{ n = 'FPU: houve preempção no giro'; ok = ($res.fpuPreemptedA + $res.fpuPreemptedB -gt 0); v = '' }
}

$fail = 0
foreach ($c in $checks) {
    $tag = if ($c.ok) { 'PASS' } else { $fail++; 'FAIL' }
    Write-Host ("[{0}] {1,-34} {2}" -f $tag, $c.n, $c.v)
}
Write-Host ("== {0}: {1} verificações, {2} falhas" -f $(if ($fail) { 'FALHOU' } else { 'OK' }), $checks.Count, $fail)
exit $fail
