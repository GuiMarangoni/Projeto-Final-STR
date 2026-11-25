<#
.SYNOPSIS
  Teste da herança de prioridade TRANSITIVA e de mutexes aninhados (PIP em
  cadeia H -> M -> L) no Renode.

.DESCRIPTION
  Compila a aplicação de teste MIROS_APP=6 e verifica, a cada período:
    - L herda o deadline de M e, transitivamente, o de H
    - L volta à urgência base ao soltar A
    - M continua herdando de H após soltar A (ainda detém B: aninhamento)
    - M volta à urgência base ao soltar B
    - o interferente X nunca começa com H bloqueada
    - nenhuma tarefa perde deadline

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tests/run-pip-chain.ps1 -Seconds 10
#>
param([int] $Seconds = 10)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'RenodeTest.psm1') -Force
Initialize-TestEnvironment | Out-Null

$build = Invoke-FirmwareBuild -BuildDir 'build/test-pip-chain' `
            -Defines @{ MIROS_APP = 6; MIROS_SCHED_EDF = 1; MIROS_PREEMPTIVE = 1 }

$vars = [ordered]@{}
foreach ($v in 'periods', 'lSawMDeadline', 'lSawHDeadline', 'lRestoredAfterUnlockA',
               'mStillInheritsAfterA', 'mRestoredAfterUnlockB', 'xStartedWhileHBlocked',
               'hMisses', 'hMaxResponseUs', 'xMisses', 'mMisses', 'lMisses',
               'minStackFree', 'Q_assertLine') {
    $vars[$v] = $v
}
$r = Invoke-RenodeRead -Elf $build.Elf -Vars $vars -Seconds $Seconds

$n = [int64]$r.periods
$checks = @(
    @{ n = 'build sem warnings'; ok = ($build.Warnings -eq 0); v = "$($build.Warnings) warnings" }
) + (Test-NoFault $r) + @(
    @{ n = "períodos executados (>= $($Seconds - 1))"; ok = ($n -ge $Seconds - 1); v = $n }
    @{ n = 'L herda o deadline de M (direta)'; ok = ($r.lSawMDeadline -ge $n); v = "$($r.lSawMDeadline)/$n" }
    @{ n = 'L herda o deadline de H (TRANSITIVA)'; ok = ($r.lSawHDeadline -ge $n); v = "$($r.lSawHDeadline)/$n" }
    @{ n = 'L restaura a base ao soltar A'; ok = ($r.lRestoredAfterUnlockA -ge $n); v = "$($r.lRestoredAfterUnlockA)/$n" }
    @{ n = 'M ainda herda de H após soltar A'; ok = ($r.mStillInheritsAfterA -ge $n); v = "$($r.mStillInheritsAfterA)/$n" }
    @{ n = 'M restaura a base ao soltar B'; ok = ($r.mRestoredAfterUnlockB -ge $n); v = "$($r.mRestoredAfterUnlockB)/$n" }
    @{ n = 'X não interfere (H nunca bloqueada)'; ok = ($r.xStartedWhileHBlocked -eq 0); v = $r.xStartedWhileHBlocked }
    @{ n = 'H sem perda de deadline (100 ms)'; ok = ($r.hMisses -eq 0); v = "$($r.hMisses) perdas, resp.máx $('{0:N1}' -f ($r.hMaxResponseUs / 1000.0)) ms" }
    @{ n = 'L, M, X sem perda de deadline'; ok = (($r.lMisses + $r.mMisses + $r.xMisses) -eq 0); v = "L=$($r.lMisses) M=$($r.mMisses) X=$($r.xMisses)" }
    @{ n = 'pilhas sem estouro'; ok = ($r.minStackFree -gt 0 -and $r.minStackFree -ne 0xFFFFFFFF); v = "menor folga=$($r.minStackFree) palavras" }
)
exit (Show-TestChecks $checks -NameWidth 40)
