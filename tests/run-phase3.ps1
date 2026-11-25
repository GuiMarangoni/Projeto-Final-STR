<#
.SYNOPSIS
  Teste automatizado da Fase 3 (produtor/consumidor) no Renode.

.DESCRIPTION
  Compila a aplicação da Fase 3 (MIROS_APP=3) em build/test-phase3, executa
  no Renode por N segundos simulados e verifica:
    - nenhuma asserção / falha de hardware, build sem warnings
    - itens íntegros (sem corrupção) e em ordem FIFO por produtor
    - conservação: produzido - consumido = itens no buffer (sem perda/duplicação)
    - os dois regimes ocorreram (trocas de modo a cada 2 s)
    - bloqueio passivo com buffer CHEIO (produtores Blocked) e VAZIO
      (consumidores Blocked), observado pelo supervisor
    - ocupação máxima = capacidade (8) e pilhas sem estouro

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-phase3.ps1 -Seconds 10
#>
param(
    [int] $Seconds = 10,
    [ValidateSet(0, 1)] [int] $Preemptive = 1
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
Initialize-TestEnvironment | Out-Null

$capacity = 8
$build = Invoke-FirmwareBuild -BuildDir "build/test-phase3-p$Preemptive" `
            -Defines @{ MIROS_APP = 3; MIROS_PREEMPTIVE = $Preemptive }

$vars = [ordered]@{
    producedA = @('produced', 0); producedB = @('produced', 4)
    c0pA = @('consumed', 0); c0pB = @('consumed', 4); c1pA = @('consumed', 8); c1pB = @('consumed', 12)
    orderErrors = 'orderErrors'; corruptErrors = 'corruptErrors'
    fullWaitsA = @('fullWaits', 0); fullWaitsB = @('fullWaits', 4)
    emptyWaitsA = @('emptyWaits', 0); emptyWaitsB = @('emptyWaits', 4)
    sawProducersBlocked = 'sawProducersBlocked'; sawConsumersBlocked = 'sawConsumersBlocked'
    maxUsed = 'maxUsed'; fifoUsed = 'fifoUsed'; modeSwitches = 'modeSwitches'
    minStackFree = 'minStackFree'; Q_assertLine = 'Q_assertLine'
}
$r = Invoke-RenodeRead -Elf $build.Elf -Vars $vars -Seconds $Seconds

$produced = [int64]$r.producedA + $r.producedB
$consumed = [int64]$r.c0pA + $r.c0pB + $r.c1pA + $r.c1pB
$inFlight = $produced - $consumed
# produced é atualizado após put() e consumed após get(): entre o fim de
# put() e a contagem, um item pode já ter sido consumido (-1 por produtor);
# itens no buffer + com consumidores ainda não contados: até capacidade + 2.
$expectedSwitches = [int][math]::Floor($Seconds / 2)

$checks = @(
    @{ n = 'build sem warnings';              ok = ($build.Warnings -eq 0);          v = "$($build.Warnings) warnings" }
) + (Test-NoFault $r) + @(
    @{ n = 'produção e consumo progridem';    ok = ($produced -gt 50 -and $consumed -gt 50); v = "produzidos=$produced consumidos=$consumed" }
    @{ n = 'ambos os produtores consumidos';  ok = (($r.c0pA + $r.c1pA) -gt 0 -and ($r.c0pB + $r.c1pB) -gt 0); v = "A=$($r.c0pA + $r.c1pA) B=$($r.c0pB + $r.c1pB)" }
    @{ n = 'ambos os consumidores ativos';    ok = (($r.c0pA + $r.c0pB) -gt 0 -and ($r.c1pA + $r.c1pB) -gt 0); v = "C0=$($r.c0pA + $r.c0pB) C1=$($r.c1pA + $r.c1pB)" }
    @{ n = 'itens íntegros (sem corrupção)';  ok = ($r.corruptErrors -eq 0);         v = $r.corruptErrors }
    @{ n = 'ordem FIFO por produtor';         ok = ($r.orderErrors -eq 0);           v = $r.orderErrors }
    @{ n = 'conservação (sem perda/duplic.)'; ok = ($inFlight -ge -2 -and $inFlight -le ($capacity + 2)); v = "produzido-consumido=$inFlight (buffer=$($r.fifoUsed))" }
    @{ n = "trocas de regime (~$expectedSwitches)"; ok = ($r.modeSwitches -ge [math]::Max(1, $expectedSwitches - 1)); v = $r.modeSwitches }
    @{ n = 'buffer encheu (ocupação máx = 8)'; ok = ($r.maxUsed -eq $capacity);      v = "max=$($r.maxUsed)" }
    @{ n = 'produtores acharam buffer cheio'; ok = (($r.fullWaitsA + $r.fullWaitsB) -gt 0); v = "A=$($r.fullWaitsA) B=$($r.fullWaitsB)" }
    @{ n = 'consumidores acharam vazio';      ok = (($r.emptyWaitsA + $r.emptyWaitsB) -gt 0); v = "A=$($r.emptyWaitsA) B=$($r.emptyWaitsB)" }
    @{ n = 'cheio: produtores Blocked';       ok = ($r.sawProducersBlocked -gt 0);   v = "$($r.sawProducersBlocked) ticks observados" }
    @{ n = 'vazio: consumidores Blocked';     ok = ($r.sawConsumersBlocked -gt 0);   v = "$($r.sawConsumersBlocked) ticks observados" }
    @{ n = 'pilhas sem estouro';              ok = ($r.minStackFree -gt 0 -and $r.minStackFree -ne 0xFFFFFFFF); v = "menor folga=$($r.minStackFree) palavras" }
)
exit (Show-TestChecks $checks)
