# Quita la tarea programada y, si se indica, borra los datos locales
# (%LOCALAPPDATA%\AIUsage, que incluye config.json con tus credenciales).
#
# Uso:
#   powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1 -BorrarDatos
#
# El mod de Windhawk se quita desde Windhawk (ver docs\INSTRUCCIONES.md).

param([switch]$BorrarDatos)

$TaskName = 'AIUsage Helper'
if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) {
    Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
    Write-Host "Tarea '$TaskName' eliminada."
} else {
    Write-Host "La tarea '$TaskName' no existe."
}

if ($BorrarDatos) {
    $AppDir = Join-Path $env:LOCALAPPDATA 'AIUsage'
    if (Test-Path $AppDir) {
        Remove-Item -Recurse -Force $AppDir
        Write-Host "Carpeta $AppDir eliminada."
    }
}
