[CmdletBinding()]
param([string]$LlvmMingwBin)

$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

New-Item -ItemType Directory -Force -Path 'build' | Out-Null

if ($LlvmMingwBin) {
    & (Join-Path $LlvmMingwBin 'x86_64-w64-mingw32-windres.exe') --codepage=65001 -i TopPin.rc -o build\TopPin.res -O res
    if ($LASTEXITCODE -ne 0) { throw 'Falló la compilación de los recursos de TopPin.' }
    & (Join-Path $LlvmMingwBin 'clang.exe') --target=x86_64-w64-windows-gnu -std=c11 -Os -flto `
        -Wall -Wextra -Werror -municode -mwindows -static '-Wl,--strip-all' `
        TopPin.c build\TopPin.res -luser32 -lshell32 -lcomctl32 -ldwmapi -lgdi32 -o build\TopPin.exe
} else {
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64' -or !(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        throw 'Ejecuta .\build.ps1 desde Developer PowerShell for VS, con destino x64 y el SDK de Windows instalado.'
    }
    & rc.exe /nologo /c 65001 /fo build\TopPin.res TopPin.rc
    if ($LASTEXITCODE -ne 0) { throw 'Falló la compilación de los recursos de TopPin.' }
    & cl.exe /nologo /TC /std:c11 /utf-8 /O1 /GL /MT /W4 /WX /Fo:build\ /Fe:build\TopPin.exe `
        TopPin.c build\TopPin.res /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /LTCG /INCREMENTAL:NO `
        /OPT:REF /OPT:ICF user32.lib shell32.lib comctl32.lib dwmapi.lib gdi32.lib
}
if ($LASTEXITCODE -ne 0) { throw 'Falló la compilación de TopPin.' }
Get-Item -LiteralPath 'build\TopPin.exe' | Select-Object FullName, Length
