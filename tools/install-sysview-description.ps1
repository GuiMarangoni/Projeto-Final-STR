<#
.SYNOPSIS
  Instala tools/SYSVIEW_MiROS.txt na pasta Description do SEGGER SystemView.

.DESCRIPTION
  O SystemView nomeia os eventos de API do MiROS (IDs 32..42) por este arquivo,
  carregado automaticamente porque o alvo envia "O=MiROS" na descrição do
  sistema. A pasta fica em "Arquivos de Programas", então a cópia pede
  elevação (UAC) se o PowerShell não estiver como administrador.
  Feche e abra o SystemView depois de instalar.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools/install-sysview-description.ps1
#>
param(
    [string] $SystemViewDir = "$env:ProgramFiles\SEGGER\SystemView"
)
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'SYSVIEW_MiROS.txt'
$dst = Join-Path $SystemViewDir 'Description'
if (-not (Test-Path $dst)) { throw "Pasta não encontrada: $dst (use -SystemViewDir)" }

try {
    Copy-Item $src $dst -Force
} catch [System.UnauthorizedAccessException] {
    Write-Host "Sem permissão em $dst; pedindo elevação (UAC)..."
    $cmd = "Copy-Item -LiteralPath '$src' -Destination '$dst' -Force"
    Start-Process powershell -Verb RunAs -Wait -ArgumentList '-NoProfile', '-Command', $cmd
}
if (Test-Path (Join-Path $dst 'SYSVIEW_MiROS.txt')) {
    Write-Host "Instalado: $(Join-Path $dst 'SYSVIEW_MiROS.txt'). Reabra o SystemView."
} else {
    throw "A cópia não foi feita."
}
