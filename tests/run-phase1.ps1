<#
.SYNOPSIS
  Teste automatizado da Fase 1 no Renode (sem placa).

.DESCRIPTION
  Compila a aplicação da Fase 1 (MIROS_APP=1, preemptiva ou cooperativa) em
  build/test-p<N>, executa no Renode por N segundos de tempo simulado, lê as
  variáveis de resultado e verifica:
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
    [int] $Seconds = 5
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
Initialize-TestEnvironment | Out-Null

$build = Invoke-FirmwareBuild -BuildDir "build/test-p$Preemptive" `
            -Defines @{ MIROS_APP = 1; MIROS_PREEMPTIVE = $Preemptive }

$vars = [ordered]@{
    pingCount = 'pingCount'; pongCount = 'pongCount'; handshakeErrors = 'handshakeErrors'
    yieldCount = 'yieldCount'; signals = 'signals'; events = 'events'
    waiterNotBlocked = 'waiterNotBlocked'; fpuErrors = 'fpuErrors'; minStackFree = 'minStackFree'
    fpuChecksA = @('fpuChecks', 0); fpuChecksB = @('fpuChecks', 4)
    fpuPreemptedA = @('fpuPreempted', 0); fpuPreemptedB = @('fpuPreempted', 4)
    Q_assertLine = 'Q_assertLine'
}
$res = Invoke-RenodeRead -Elf $build.Elf -Vars $vars -Seconds $Seconds

# Preemptivo: período exato (±1). Cooperativo: o ticker só roda quando a
# thread atual cede a CPU e OS_delay é relativo, então a latência se acumula
# a cada período; aceita-se até 10% a menos (comportamento esperado).
$expSignals = $Seconds * 10
$minSignals = if ($Preemptive -eq 1) { $expSignals - 1 } else { [int]($expSignals * 0.9) }
$checks = @(
    @{ n = 'build sem warnings';               ok = ($build.Warnings -eq 0);                     v = "$($build.Warnings) warnings" }
) + (Test-NoFault $res) + @(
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
exit (Show-TestChecks $checks)
