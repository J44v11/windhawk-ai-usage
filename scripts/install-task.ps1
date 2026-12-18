# Crea (o actualiza) la tarea programada que ejecuta el helper cada 5 minutos
# y al iniciar sesion, sin mostrar ninguna ventana.
#
# Uso:  powershell -ExecutionPolicy Bypass -File scripts\install-task.ps1

$ErrorActionPreference = 'Stop'

$TaskName  = 'AIUsage Helper'
$ProjectDir = Split-Path -Parent $PSScriptRoot
$Helper    = Join-Path $ProjectDir 'helper\ai_usage_helper.py'
$AppDir    = Join-Path $env:LOCALAPPDATA 'AIUsage'

# pythonw.exe = Python sin ventana de consola.
$python = (Get-Command python.exe -ErrorAction Stop).Source
$pythonw = Join-Path (Split-Path $python) 'pythonw.exe'
if (-not (Test-Path $pythonw)) { throw "No se encontro pythonw.exe junto a $python" }

New-Item -ItemType Directory -Force -Path $AppDir | Out-Null

$action = New-ScheduledTaskAction -Execute $pythonw -Argument "-I `"$Helper`"" -WorkingDirectory $AppDir

$atLogon = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$every5  = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(1) `
            -RepetitionInterval (New-TimeSpan -Minutes 5)

$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
            -StartWhenAvailable -MultipleInstances IgnoreNew `
            -ExecutionTimeLimit (New-TimeSpan -Minutes 2)

$principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Limited

Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger @($atLogon, $every5) `
    -Settings $settings -Principal $principal `
    -Description 'Actualiza %LOCALAPPDATA%\AIUsage\usage.json para el mod de Windhawk "AI Usage".' -Force | Out-Null

Start-ScheduledTask -TaskName $TaskName
Write-Host "Tarea '$TaskName' creada y ejecutada una vez."
