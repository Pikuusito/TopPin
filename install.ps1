[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$source = Join-Path $PSScriptRoot 'build\TopPin.exe'
if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
    throw 'Primero compila TopPin con .\build.ps1.'
}

$programs = [Environment]::GetFolderPath('Programs')
$local = [Environment]::GetFolderPath('LocalApplicationData')
if (!$programs -or !$local) { throw 'Windows no devolvió las carpetas del usuario.' }

$directory = Join-Path $local 'Programs\TopPin'
$installed = Join-Path $directory 'TopPin.exe'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
Copy-Item -LiteralPath $source -Destination $installed -Force

$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut((Join-Path $programs 'TopPin.lnk'))
$shortcut.TargetPath = $installed
$shortcut.WorkingDirectory = $directory
$shortcut.Description = 'Ancla la ventana activa por encima de las demás con un atajo.'
$shortcut.Save()
Write-Output 'TopPin está instalado. Búscalo por nombre en Inicio.'
