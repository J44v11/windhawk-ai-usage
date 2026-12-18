"""
AI Usage helper
===============

Consulta el uso de las suscripciones (Claude y, opcionalmente, Antigravity)
y lo guarda en %LOCALAPPDATA%\\AIUsage\\usage.json para que el mod de
Windhawk lo muestre en la barra de tareas.

- Solo usa la biblioteca estandar de Python.
- Las credenciales se leen de %LOCALAPPDATA%\\AIUsage\\config.json, que
  rellena el usuario. Este script NUNCA escribe credenciales en el log ni
  en usage.json.
- usage.json se escribe de forma atomica (archivo temporal + reemplazo).
- Si una consulta falla se conserva el ultimo dato bueno de ese servicio.

Uso:
    pythonw ai_usage_helper.py            (normal, sin ventana)
    python  ai_usage_helper.py --verbose  (prueba manual, muestra el resultado)
"""

from __future__ import annotations

import datetime as dt
import gzip
import json
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

APP_DIR = os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "AIUsage")
CONFIG_PATH = os.path.join(APP_DIR, "config.json")
USAGE_PATH = os.path.join(APP_DIR, "usage.json")
STATE_PATH = os.path.join(APP_DIR, "state.json")
LOG_PATH = os.path.join(APP_DIR, "helper.log")

SCHEMA_VERSION = 1
HTTP_TIMEOUT = 20
USER_AGENT = (
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
)

VERBOSE = "--verbose" in sys.argv


# --------------------------------------------------------------------------
# Utilidades
# --------------------------------------------------------------------------

def log(msg: str) -> None:
    """Escribe una linea en helper.log (sin datos sensibles)."""
    line = f"{dt.datetime.now().isoformat(timespec='seconds')}  {msg}"
    if VERBOSE:
        print(line)
    try:
        os.makedirs(APP_DIR, exist_ok=True)
        # Rotacion sencilla: si pasa de 256 KB se recorta.
        if os.path.exists(LOG_PATH) and os.path.getsize(LOG_PATH) > 256 * 1024:
            with open(LOG_PATH, "r", encoding="utf-8", errors="ignore") as f:
                tail = f.readlines()[-200:]
            with open(LOG_PATH, "w", encoding="utf-8") as f:
                f.writelines(tail)
        with open(LOG_PATH, "a", encoding="utf-8") as f:
            f.write(line + "\n")
    except OSError:
        pass


def read_json(path: str, default):
    try:
        with open(path, "r", encoding="utf-8-sig") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def write_json_atomic(path: str, data) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".tmp-", suffix=".json", dir=os.path.dirname(path))
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False, indent=2)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            try:
                os.remove(tmp)
            except OSError:
                pass


def iso_to_epoch(value) -> int | None:
    """Convierte '2026-12-17T15:00:00.123+00:00' (o un numero) a epoch."""
    if value is None:
        return None
    if isinstance(value, (int, float)):
        return int(value / 1000) if value > 10_000_000_000 else int(value)
    try:
        text = str(value).strip().replace("Z", "+00:00")
        # Python 3.11 acepta fracciones de cualquier longitud en fromisoformat.
        return int(dt.datetime.fromisoformat(text).timestamp())
    except ValueError:
        return None


def clamp_percent(value) -> float | None:
    try:
        v = float(value)
    except (TypeError, ValueError):
        return None
    return max(0.0, min(100.0, v))


class HttpError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status


PREFER_CURL = {"value": False}


def http_get_json(url: str, headers: dict) -> dict:
    """GET con urllib; si Cloudflare lo bloquea, reintenta con curl.exe.

    Si ya se vio que urllib esta bloqueado, se usa curl.exe directamente.
    """
    if PREFER_CURL["value"]:
        return curl_get_json(url, headers)
    req = urllib.request.Request(url, headers=headers, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT, context=ssl.create_default_context()) as resp:
            raw = resp.read()
            if resp.headers.get("Content-Encoding") == "gzip":
                raw = gzip.decompress(raw)
            return json.loads(raw.decode("utf-8"))
    except urllib.error.HTTPError as e:
        body = e.read()[:400].decode("utf-8", errors="ignore")
        looks_like_cf = "cloudflare" in body.lower() or "<html" in body.lower()
        if e.code in (401,) and not looks_like_cf:
            raise HttpError(e.code, "credencial no valida o caducada")
        if e.code == 403 and not looks_like_cf:
            raise HttpError(e.code, "acceso denegado (credencial caducada?)")
        if looks_like_cf:
            log(f"urllib bloqueado ({e.code}); se usara curl.exe")
            PREFER_CURL["value"] = True
            return curl_get_json(url, headers)
        raise HttpError(e.code, f"HTTP {e.code}")


def curl_get_json(url: str, headers: dict) -> dict:
    curl = shutil.which("curl.exe") or shutil.which("curl")
    if not curl:
        raise HttpError(0, "bloqueado y curl.exe no disponible")
    # Las cabeceras se pasan por un archivo temporal para que no aparezcan
    # en la linea de comandos (visible para otros procesos).
    fd, hdr_file = tempfile.mkstemp(prefix=".hdr-", suffix=".txt", dir=APP_DIR)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            for k, v in headers.items():
                f.write(f"{k}: {v}\n")
        flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        out = subprocess.run(
            [curl, "-s", "--compressed", "-m", str(HTTP_TIMEOUT), "-H", f"@{hdr_file}",
             "-w", "\n%{http_code}", url],
            capture_output=True, timeout=HTTP_TIMEOUT + 5, creationflags=flags,
        )
    finally:
        try:
            os.remove(hdr_file)
        except OSError:
            pass
    text = out.stdout.decode("utf-8", errors="ignore")
    body, _, code = text.rpartition("\n")
    status = int(code) if code.strip().isdigit() else 0
    if status != 200:
        raise HttpError(status, f"HTTP {status} (curl)")
    return json.loads(body)


# --------------------------------------------------------------------------
# Claude (claude.ai)
# --------------------------------------------------------------------------

def claude_headers(session_key: str) -> dict:
    return {
        "Cookie": f"sessionKey={session_key}",
        "User-Agent": USER_AGENT,
        "Accept": "application/json",
        "Accept-Language": "es-ES,es;q=0.9,en;q=0.8",
        "Referer": "https://claude.ai/settings/usage",
        "Origin": "https://claude.ai",
        "anthropic-client-platform": "web_claude_ai",
    }


def claude_find_org(headers: dict) -> str:
    orgs = http_get_json("https://claude.ai/api/organizations", headers)
    if not isinstance(orgs, list) or not orgs:
        raise HttpError(0, "no se encontro ninguna organizacion")
    # Preferimos la organizacion con capacidad de chat (la de la suscripcion).
    for org in orgs:
        caps = org.get("capabilities") or []
        if "chat" in caps or "claude_pro" in caps or "claude_max" in caps:
            return org["uuid"]
    return orgs[0]["uuid"]


def parse_claude_window(block) -> dict | None:
    if not isinstance(block, dict):
        return None
    pct = clamp_percent(block.get("utilization"))
    if pct is None:
        return None
    return {"percent": round(pct, 1), "resets_at": iso_to_epoch(block.get("resets_at"))}


def fetch_claude(cfg: dict, state: dict) -> dict:
    session_key = (cfg.get("sessionKey") or "").strip()
    if not session_key or session_key.startswith("PEGA_"):
        raise HttpError(0, "falta sessionKey en config.json")
    headers = claude_headers(session_key)
    PREFER_CURL["value"] = bool(state.get("claude_prefer_curl"))

    org_id = (cfg.get("orgId") or "").strip() or state.get("claude_org_id")
    if not org_id:
        org_id = claude_find_org(headers)
        state["claude_org_id"] = org_id

    try:
        data = http_get_json(f"https://claude.ai/api/organizations/{org_id}/usage", headers)
    except HttpError as e:
        # Si el orgId guardado ya no vale, lo buscamos de nuevo una vez.
        if e.status in (403, 404) and not cfg.get("orgId"):
            state.pop("claude_org_id", None)
            org_id = claude_find_org(headers)
            state["claude_org_id"] = org_id
            data = http_get_json(f"https://claude.ai/api/organizations/{org_id}/usage", headers)
        else:
            raise

    state["claude_prefer_curl"] = PREFER_CURL["value"]
    five = parse_claude_window(data.get("five_hour"))
    week = parse_claude_window(data.get("seven_day"))
    if five is None and week is None:
        raise HttpError(0, "respuesta sin datos de uso (cambio la API?)")
    return {"five_hour": five, "seven_day": week}


# --------------------------------------------------------------------------
# Antigravity
# --------------------------------------------------------------------------

AGY_TIMEOUT = 90


def find_agy(cfg: dict) -> str | None:
    """Localiza agy.exe (Antigravity CLI oficial de Google)."""
    candidates = [
        (cfg.get("agyPath") or "").strip(),
        shutil.which("agy") or "",
        os.path.join(os.environ.get("LOCALAPPDATA", ""), "Microsoft", "WinGet", "Links", "agy.exe"),
        os.path.join(os.environ.get("LOCALAPPDATA", ""), "agy", "bin", "agy.exe"),
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    return None


def short_group_name(name: str) -> str:
    n = (name or "").strip()
    low = n.lower()
    if low.startswith("gemini"):
        return "Gemini"
    if "claude" in low or "gpt" in low:
        return "Claude/GPT"
    return n.replace(" models", "").replace(" Models", "") or "?"


def fetch_antigravity(cfg: dict, state: dict) -> dict:
    """Lee la cuota con el comando oficial `agy usage --json`.

    No necesita credenciales propias: usa la sesion con la que el usuario
    inicio sesion en Antigravity / Antigravity CLI.
    """
    agy = find_agy(cfg)
    if not agy:
        raise HttpError(0, "no se encuentra Antigravity CLI (agy.exe)")

    env = dict(os.environ)
    env["AGY_CLI_DISABLE_AUTO_UPDATE"] = "true"
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="agy-", dir=APP_DIR) as workdir:
        try:
            out = subprocess.run(
                [agy, "usage", "--json"],
                stdin=subprocess.DEVNULL, capture_output=True, timeout=AGY_TIMEOUT,
                cwd=workdir, env=env, creationflags=flags,
            )
        except subprocess.TimeoutExpired:
            raise HttpError(0, "agy usage tardo demasiado")

    text = out.stdout.decode("utf-8", errors="ignore").strip()
    if out.returncode != 0 or not text:
        raise HttpError(0, f"agy usage fallo (codigo {out.returncode}); quiza hay que iniciar sesion con 'agy login'")
    try:
        data = json.loads(text[text.find("{"):])
    except ValueError:
        raise HttpError(0, "respuesta de agy no valida")

    payload = data.get("command", {}).get("data") if isinstance(data.get("command"), dict) else None
    groups = (payload or data).get("groups") or []

    models = []
    for g in groups:
        gname = short_group_name(g.get("name", ""))
        for b in g.get("buckets") or []:
            frac = b.get("remaining_fraction", b.get("remainingFraction"))
            if frac is None:
                continue
            used = clamp_percent((1.0 - float(frac)) * 100.0)
            window = (b.get("window") or "").lower()
            label = "5 h" if window in ("5h", "five_hour") else ("semanal" if window == "weekly" else window)
            models.append({
                "name": f"{gname} {label}",
                "percent": round(used, 1),
                "resets_at": iso_to_epoch(b.get("reset_time", b.get("resetTime"))),
            })

    if not models:
        raise HttpError(0, "agy no devolvio datos de cuota")

    worst = max(models, key=lambda m: m["percent"])
    return {"percent": worst["percent"], "resets_at": worst["resets_at"], "models": models}


# --------------------------------------------------------------------------
# Programa principal
# --------------------------------------------------------------------------

SERVICES = {
    "claude": fetch_claude,
    "antigravity": fetch_antigravity,
}


def main() -> int:
    os.makedirs(APP_DIR, exist_ok=True)
    config = read_json(CONFIG_PATH, None)
    if config is None:
        log("No existe config.json o no es valido: " + CONFIG_PATH)
        config = {}

    state = read_json(STATE_PATH, {})
    previous = read_json(USAGE_PATH, {})
    now = int(time.time())

    result = {
        "schema": SCHEMA_VERSION,
        "updated_at": now,
        "updated_at_iso": dt.datetime.fromtimestamp(now).isoformat(timespec="seconds"),
    }

    for name, fetch in SERVICES.items():
        svc_cfg = config.get(name) or {}
        prev = previous.get(name) if isinstance(previous.get(name), dict) else {}
        if not svc_cfg.get("enabled", True):
            result[name] = {"enabled": False}
            continue
        try:
            data = fetch(svc_cfg, state)
            result[name] = {"enabled": True, "ok": True, "fetched_at": now, "error": None, **data}
            log(f"{name}: OK")
        except Exception as e:  # noqa: BLE001 - queremos conservar el ultimo dato bueno
            msg = str(e) or e.__class__.__name__
            kept = {k: v for k, v in prev.items() if k not in ("ok", "error", "enabled")}
            result[name] = {"enabled": True, "ok": False, "error": msg, **kept}
            log(f"{name}: ERROR {msg}")

    write_json_atomic(USAGE_PATH, result)
    write_json_atomic(STATE_PATH, state)

    if VERBOSE:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
