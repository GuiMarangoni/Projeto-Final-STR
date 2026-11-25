# RenodeTest.psm1 — funções comuns dos testes automatizados no Renode.
#
#   Invoke-FirmwareBuild : configura/compila uma variante do firmware
#   Invoke-RenodeRead    : executa N s simulados e lê variáveis do ELF
#   Show-TestChecks      : imprime PASS/FAIL e devolve o nº de falhas
#
# Caminhos passados ao Renode são relativos à raiz do projeto (o Renode não
# aceita espaços em caminhos literais).

function Initialize-TestEnvironment {
    param([string] $ToolchainBin = "C:\msys64\ucrt64\bin")
    $root = Split-Path -Parent $PSScriptRoot
    Set-Location $root
    if ($env:PATH -notlike "*$ToolchainBin*") { $env:PATH = "$ToolchainBin;$env:PATH" }
    return $root
}

function Get-RenodePath {
    if ($env:RENODE) { return $env:RENODE }
    return "$env:LOCALAPPDATA\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe"
}

<#
.SYNOPSIS Configura e compila o firmware em $BuildDir com as definições dadas.
.OUTPUTS  @{ Elf = <caminho relativo>; Warnings = <n> }
#>
function Invoke-FirmwareBuild {
    param(
        [Parameter(Mandatory)] [string] $BuildDir,
        [hashtable] $Defines = @{}
    )
    $defs = ($Defines.GetEnumerator() | ForEach-Object { "-D$($_.Key)=$($_.Value)" }) -join ' '
    Write-Host "== build ($BuildDir $defs)"
    cmd /c "cmake -S . -B $BuildDir -G Ninja -DCMAKE_TOOLCHAIN_FILE=gcc-arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Debug $defs >nul 2>&1"
    if ($LASTEXITCODE -ne 0) { throw "cmake configure falhou ($BuildDir)" }
    $out = cmd /c "cmake --build $BuildDir 2>&1"
    if ($LASTEXITCODE -ne 0) { $out | Write-Host; throw "build falhou ($BuildDir)" }
    return @{
        Elf      = "$BuildDir/str-miros-stm32.elf"
        Warnings = @($out | Select-String -Pattern 'warning:').Count
    }
}

<#
.SYNOPSIS Executa o ELF no Renode por $Seconds (tempo simulado) e lê variáveis.
.PARAMETER Vars  Ordered hashtable: nome -> 'símbolo' ou @('símbolo', offsetBytes)
.OUTPUTS  hashtable nome -> UInt32, mais 'PC' e 'PCFunction'
#>
function Invoke-RenodeRead {
    param(
        [Parameter(Mandatory)] [string] $Elf,
        [Parameter(Mandatory)] [System.Collections.Specialized.OrderedDictionary] $Vars,
        [int] $Seconds = 5,
        [int] $TimeoutSec = 300
    )
    $root = (Get-Location).Path
    $bd = Split-Path -Parent $Elf
    $sym = @{}
    foreach ($l in (arm-none-eabi-nm $Elf)) {
        if ($l -match '^([0-9a-f]{8}) [BbDd] (\S+)$') { $sym[$Matches[2]] = [Convert]::ToUInt32($Matches[1], 16) }
    }
    $resc = @('logLevel 3', ('emulation RunFor "00:00:{0:D2}"' -f $Seconds))
    foreach ($k in $Vars.Keys) {
        $v = $Vars[$k]
        if ($v -is [array]) {
            # cuidado: @('x', $a + 4) vira ('x', $a) + 4 no PowerShell; use @('x', ($a + 4))
            if ($v.Count -ne 2) { throw "variável '$k': esperado @('símbolo', offset), recebido $($v.Count) elementos" }
            $base = $sym[$v[0]]; $off = $v[1]
        } else { $base = $sym[$v]; $off = 0 }
        if ($null -eq $base) { throw "símbolo não encontrado no ELF: $v" }
        $resc += "echo `"VAL $k`""
        $resc += ('sysbus ReadDoubleWord 0x{0:X8}' -f ($base + $off))
    }
    $resc += 'echo "VAL PC"', 'cpu0 PC', 'quit'
    Set-Content "$bd/read-test.resc" $resc -Encoding ascii

    Write-Host "== Renode: $Seconds s simulados"
    $out = "$bd/renode-out.txt"
    $renodeArgs = @('--disable-gui', '--plain', '--console', '-e',
                    "`"`$binpath=@$Elf; include @str-renode.resc; include @$bd/read-test.resc`"")
    $p = Start-Process -FilePath (Get-RenodePath) -WorkingDirectory $root -ArgumentList $renodeArgs `
            -RedirectStandardOutput $out -RedirectStandardError "$bd/renode-err.txt" -NoNewWindow -PassThru
    if (-not $p.WaitForExit($TimeoutSec * 1000)) { $p.Kill(); throw "Renode não terminou em $TimeoutSec s" }

    $res = @{}; $cur = $null
    foreach ($l in Get-Content $out) {
        if ($l -match '^VAL (\w+)$') { $cur = $Matches[1] }
        elseif ($cur -and $l -match '^0x([0-9A-Fa-f]+)$') { $res[$cur] = [Convert]::ToUInt32($Matches[1], 16); $cur = $null }
    }
    if ($res.Count -lt ($Vars.Count + 1)) { Get-Content $out -Tail 20 | Write-Host; throw "saída do Renode incompleta" }
    $res.PCFunction = (arm-none-eabi-addr2line -f -C -e $Elf ('0x{0:X8}' -f $res.PC) | Select-Object -First 1)
    return $res
}

<#
.SYNOPSIS Imprime as verificações (@{ n = nome; ok = bool; v = valor }) e devolve as falhas.
#>
function Show-TestChecks {
    param([Parameter(Mandatory)] [array] $Checks, [int] $NameWidth = 34)
    $fail = 0
    foreach ($c in $Checks) {
        $tag = if ($c.ok) { 'PASS' } else { $fail++; 'FAIL' }
        Write-Host ("[{0}] {1} {2}" -f $tag, $c.n.PadRight($NameWidth), $c.v)
    }
    Write-Host ("== {0}: {1} verificações, {2} falhas" -f $(if ($fail) { 'FALHOU' } else { 'OK' }), $Checks.Count, $fail)
    return $fail
}

<# Verificação padrão: CPU fora de handlers de falha/asserção. #>
function Test-NoFault {
    param([Parameter(Mandatory)] [hashtable] $Result)
    return @(
        @{ n = 'sem asserção (Q_assertLine=0)'; ok = ($Result.Q_assertLine -eq 0); v = $Result.Q_assertLine }
        @{ n = 'CPU fora de handler de falha'
           ok = ($Result.PCFunction -notmatch 'Fault|Default_Handler|Q_onAssert|threadReturnTrap')
           v = $Result.PCFunction }
    )
}

Export-ModuleMember -Function Initialize-TestEnvironment, Get-RenodePath, Invoke-FirmwareBuild, `
    Invoke-RenodeRead, Show-TestChecks, Test-NoFault
