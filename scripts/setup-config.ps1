# Crea la carpeta de datos %LOCALAPPDATA%\AIUsage, copia la plantilla de
# config.json (sin credenciales) si aun no existe y la abre en el Bloc de notas
# para que el usuario pegue su sessionKey.
#
# Uso:  powershell -ExecutionPolicy Bypass -File scripts\setup-config.ps1

$AppDir   = Join-Path $env:LOCALAPPDATA 'AIUsage'
$Config   = Join-Path $AppDir 'config.json'
$Template = Join-Path (Split-Path -Parent $PSScriptRoot) 'config\config.example.json'

New-Item -ItemType Directory -Force -Path $AppDir | Out-Null
if (-not (Test-Path $Config)) {
    Copy-Item $Template $Config
    Write-Host "Plantilla creada en $Config"
} else {
    Write-Host "Ya existe $Config (no se ha tocado)"
}
Start-Process notepad.exe -ArgumentList "`"$Config`""
