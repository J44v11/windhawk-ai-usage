# windhawk-ai-usage

Panel compacto en la barra de tareas de Windows que muestra el uso de las
suscripciones de **Claude** y **Antigravity** (% y tiempo hasta el reinicio).

```
Claude 46% · 3h 50m
AG N/D
```

![Panel en la barra de tareas](docs/captura.png)

## Estructura

| Carpeta | Contenido |
|---|---|
| `mod/` | Mod de Windhawk (`ai-usage-taskbar.wh.cpp`). Solo lee `usage.json`, sin red. |
| `helper/` | Programa en Python (solo biblioteca estándar) que consulta el uso y escribe `usage.json`. |
| `docs/` | Captura del panel. |
| `config/` | Plantilla `config.example.json` (sin credenciales). |
| `scripts/` | Crear la configuración y crear / quitar la tarea programada. |

## Instalar

1. Copia la plantilla de configuración y pega tu `sessionKey` de Claude:
   `powershell -ExecutionPolicy Bypass -File scripts\setup-config.ps1`
2. Crea la tarea programada del helper (necesita Python 3):
   `powershell -ExecutionPolicy Bypass -File scripts\install-task.ps1`
3. En Windhawk: **Create a New Mod**, sustituye el código por el de
   `mod/ai-usage-taskbar.wh.cpp`, pulsa **Compile Mod** y después **Exit Editing Mode**.

Para quitarlo: `scripts\uninstall.ps1` y elimina el mod en Windhawk.

## Cómo funciona

1. La tarea programada **AIUsage Helper** ejecuta `helper/ai_usage_helper.py`
   cada 5 minutos y al iniciar sesión (con `pythonw`, sin ventana).
2. El helper lee `%LOCALAPPDATA%\AIUsage\config.json`, consulta el uso y
   escribe `%LOCALAPPDATA%\AIUsage\usage.json` de forma atómica. Si algo falla,
   conserva el último dato bueno.
3. El mod de Windhawk lee `usage.json` cada 20 s y dibuja el panel.

Los datos locales (config, usage, log) viven en `%LOCALAPPDATA%\AIUsage`,
**fuera** de esta carpeta, para que las credenciales nunca acaben en el proyecto.

## Avisos

- Los endpoints usados no son oficiales y pueden cambiar sin aviso.
- `sessionKey` da acceso completo a tu cuenta de Claude: no compartas
  `config.json` ni capturas donde se vea.
- No tiene coste: no usa ninguna API de pago.

