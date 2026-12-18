// ==WindhawkMod==
// @id              ai-usage-taskbar
// @name            AI Usage en la barra de tareas
// @description     Muestra en la barra de tareas el uso de tus suscripciones de Claude y Antigravity (% y tiempo hasta el reinicio).
// @version         1.0.2
// @author          Javier
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lgdiplus -lshell32 -lcomctl32 -luser32 -lgdi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# AI Usage en la barra de tareas

![Panel en la barra de tareas](https://raw.githubusercontent.com/J44v11/windhawk-ai-usage/main/docs/captura.png)

Muestra dos lineas compactas en la barra de tareas, por ejemplo:

    Claude 46% · 3h 50m
    AG N/D

- **Claude**: uso (de la sesion de 5 h o la semanal, la mas gastada) y tiempo hasta el reinicio.
  Al pasar el raton se ve tambien el uso semanal.
- **AG (Antigravity)**: uso de la cuota y tiempo hasta el reinicio (si hay dato).

Color segun el uso mas alto de cada linea: verde (< 60 %), ambar (< 85 %),
rojo (>= 85 %). Si el dato tiene mas de 15 minutos se muestra atenuado.

Este mod **no se conecta a internet**: solo lee el archivo `usage.json` que
genera el programa auxiliar (helper de Python) cada 5 minutos.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- jsonPath: "%LOCALAPPDATA%\\AIUsage\\usage.json"
  $name: Ruta de usage.json
  $description: Archivo que genera el helper de Python.
- refreshSeconds: 20
  $name: Intervalo de refresco (segundos)
- fontSize: 11
  $name: Tamano de letra
- showClaude: true
  $name: Mostrar Claude
- showAntigravity: true
  $name: Mostrar Antigravity
- anchor: left
  $name: Posicion
  $options:
    - left: Izquierda de la barra
    - center: Centro de la barra
    - right: Derecha de la barra (junto a la bandeja)
- offsetX: 12
  $name: Desplazamiento horizontal (px)
  $description: Distancia desde el borde elegido. Con "Centro", positivo mueve a la derecha.
- offsetY: 0
  $name: Desplazamiento vertical (px)
- maxWidth: 220
  $name: Ancho maximo (px)
- showBackground: true
  $name: Fondo oscuro semitransparente
- staleMinutes: 15
  $name: Minutos para considerar el dato antiguo
*/
// ==/WindhawkModSettings==

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <gdiplus.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// --------------------------------------------------------------------------
// Ajustes
// --------------------------------------------------------------------------

struct Settings {
    std::wstring jsonPath;
    int refreshSeconds = 20;
    int fontSize = 11;
    bool showClaude = true;
    bool showAntigravity = true;
    int anchor = 0;  // 0 izquierda, 1 centro, 2 derecha
    int offsetX = 12;
    int offsetY = 0;
    int maxWidth = 220;
    bool showBackground = true;
    int staleMinutes = 15;
};

static std::mutex g_settingsMutex;
static Settings g_settings;

static int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void LoadSettings() {
    Settings s;
    PCWSTR path = Wh_GetStringSetting(L"jsonPath");
    WCHAR expanded[MAX_PATH * 2] = {};
    ExpandEnvironmentStringsW(path && *path ? path : L"%LOCALAPPDATA%\\AIUsage\\usage.json",
                              expanded, ARRAYSIZE(expanded));
    s.jsonPath = expanded;
    Wh_FreeStringSetting(path);

    s.refreshSeconds = ClampInt(Wh_GetIntSetting(L"refreshSeconds"), 5, 600);
    s.fontSize = ClampInt(Wh_GetIntSetting(L"fontSize"), 7, 24);
    s.showClaude = Wh_GetIntSetting(L"showClaude") != 0;
    s.showAntigravity = Wh_GetIntSetting(L"showAntigravity") != 0;

    PCWSTR anchor = Wh_GetStringSetting(L"anchor");
    if (anchor && wcscmp(anchor, L"center") == 0) s.anchor = 1;
    else if (anchor && wcscmp(anchor, L"right") == 0) s.anchor = 2;
    else s.anchor = 0;
    Wh_FreeStringSetting(anchor);

    s.offsetX = ClampInt(Wh_GetIntSetting(L"offsetX"), -3000, 3000);
    s.offsetY = ClampInt(Wh_GetIntSetting(L"offsetY"), -100, 100);
    s.maxWidth = ClampInt(Wh_GetIntSetting(L"maxWidth"), 60, 800);
    s.showBackground = Wh_GetIntSetting(L"showBackground") != 0;
    s.staleMinutes = ClampInt(Wh_GetIntSetting(L"staleMinutes"), 1, 1440);

    std::lock_guard<std::mutex> lock(g_settingsMutex);
    g_settings = s;
}

static Settings GetSettings() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_settings;
}

// --------------------------------------------------------------------------
// Lector JSON minimo (solo lo necesario para usage.json)
// --------------------------------------------------------------------------

struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::wstring s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::wstring, JVal>> obj;

    const JVal* Get(const wchar_t* key) const {
        if (type != Obj) return nullptr;
        for (auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    double NumOr(const wchar_t* key, double def) const {
        const JVal* v = Get(key);
        return (v && v->type == Num) ? v->n : def;
    }
    bool BoolOr(const wchar_t* key, bool def) const {
        const JVal* v = Get(key);
        return (v && v->type == Bool) ? v->b : def;
    }
    std::wstring StrOr(const wchar_t* key, const wchar_t* def) const {
        const JVal* v = Get(key);
        return (v && v->type == Str) ? v->s : std::wstring(def);
    }
};

class JParser {
   public:
    JParser(const wchar_t* b, const wchar_t* e) : p(b), end(e) {}
    bool Parse(JVal& out) {
        bool ok = Value(out, 0);
        Ws();
        return ok;
    }

   private:
    const wchar_t* p;
    const wchar_t* end;

    void Ws() {
        while (p < end && (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n' || *p == 0xFEFF)) p++;
    }
    bool Lit(const wchar_t* lit) {
        size_t n = wcslen(lit);
        if ((size_t)(end - p) < n || wcsncmp(p, lit, n) != 0) return false;
        p += n;
        return true;
    }
    bool String(std::wstring& out) {
        if (p >= end || *p != L'"') return false;
        p++;
        while (p < end && *p != L'"') {
            if (*p == L'\\') {
                p++;
                if (p >= end) return false;
                switch (*p) {
                    case L'n': out += L'\n'; break;
                    case L't': out += L'\t'; break;
                    case L'r': out += L'\r'; break;
                    case L'b': out += L'\b'; break;
                    case L'f': out += L'\f'; break;
                    case L'u': {
                        if (end - p < 5) return false;
                        wchar_t buf[5] = {p[1], p[2], p[3], p[4], 0};
                        out += (wchar_t)wcstoul(buf, nullptr, 16);
                        p += 4;
                        break;
                    }
                    default: out += *p; break;
                }
                p++;
            } else {
                out += *p++;
            }
        }
        if (p >= end) return false;
        p++;
        return true;
    }
    bool Value(JVal& v, int depth) {
        if (depth > 32) return false;
        Ws();
        if (p >= end) return false;
        wchar_t c = *p;
        if (c == L'{') {
            v.type = JVal::Obj;
            p++;
            Ws();
            if (p < end && *p == L'}') { p++; return true; }
            while (true) {
                Ws();
                std::wstring key;
                if (!String(key)) return false;
                Ws();
                if (p >= end || *p != L':') return false;
                p++;
                JVal child;
                if (!Value(child, depth + 1)) return false;
                v.obj.emplace_back(std::move(key), std::move(child));
                Ws();
                if (p < end && *p == L',') { p++; continue; }
                if (p < end && *p == L'}') { p++; return true; }
                return false;
            }
        }
        if (c == L'[') {
            v.type = JVal::Arr;
            p++;
            Ws();
            if (p < end && *p == L']') { p++; return true; }
            while (true) {
                JVal child;
                if (!Value(child, depth + 1)) return false;
                v.arr.push_back(std::move(child));
                Ws();
                if (p < end && *p == L',') { p++; continue; }
                if (p < end && *p == L']') { p++; return true; }
                return false;
            }
        }
        if (c == L'"') { v.type = JVal::Str; return String(v.s); }
        if (Lit(L"true")) { v.type = JVal::Bool; v.b = true; return true; }
        if (Lit(L"false")) { v.type = JVal::Bool; v.b = false; return true; }
        if (Lit(L"null")) { v.type = JVal::Null; return true; }
        wchar_t* numEnd = nullptr;
        v.n = wcstod(p, &numEnd);
        if (numEnd == p) return false;
        v.type = JVal::Num;
        p = numEnd;
        return true;
    }
};

static bool LoadJsonFile(const std::wstring& path, JVal& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 2 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::string bytes((size_t)size.QuadPart, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    bytes.resize(read);
    int wlen = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring text(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), text.data(), wlen);
    JParser parser(text.data(), text.data() + text.size());
    return parser.Parse(out) && out.type == JVal::Obj;
}

// --------------------------------------------------------------------------
// Modelo de datos
// --------------------------------------------------------------------------

struct UsageWindow {
    bool has = false;
    double percent = 0;
    long long resetsAt = 0;
};

struct ModelUsage {
    std::wstring name;
    UsageWindow w;
};

struct ServiceData {
    bool present = false;   // aparece en usage.json
    bool enabled = true;
    bool ok = false;
    bool hasData = false;
    long long fetchedAt = 0;
    std::wstring error;
    UsageWindow main;       // ventana mostrada en la linea
    UsageWindow secondary;  // (Claude) semanal
    std::vector<ModelUsage> models;  // (Antigravity) detalle por modelo
};

struct UsageSnapshot {
    bool fileOk = false;
    ServiceData claude;
    ServiceData antigravity;
};

static UsageWindow ReadWindow(const JVal* v) {
    UsageWindow w;
    if (!v || v->type != JVal::Obj) return w;
    const JVal* pct = v->Get(L"percent");
    if (!pct || pct->type != JVal::Num) return w;
    w.has = true;
    w.percent = pct->n;
    w.resetsAt = (long long)v->NumOr(L"resets_at", 0);
    return w;
}

static ServiceData ReadService(const JVal& root, const wchar_t* key, bool isClaude) {
    ServiceData d;
    const JVal* s = root.Get(key);
    if (!s || s->type != JVal::Obj) return d;
    d.present = true;
    d.enabled = s->BoolOr(L"enabled", true);
    d.ok = s->BoolOr(L"ok", false);
    d.fetchedAt = (long long)s->NumOr(L"fetched_at", 0);
    d.error = s->StrOr(L"error", L"");
    if (isClaude) {
        d.main = ReadWindow(s->Get(L"five_hour"));
        d.secondary = ReadWindow(s->Get(L"seven_day"));
        if (!d.main.has && d.secondary.has) {
            d.main = d.secondary;
            d.secondary = UsageWindow{};
        }
    } else {
        d.main = ReadWindow(s);
        const JVal* models = s->Get(L"models");
        if (models && models->type == JVal::Arr) {
            for (auto& m : models->arr) {
                ModelUsage mu;
                mu.name = m.StrOr(L"name", L"?");
                mu.w = ReadWindow(&m);
                if (mu.w.has) d.models.push_back(mu);
            }
        }
    }
    d.hasData = d.main.has;
    return d;
}

static UsageSnapshot ReadUsage(const std::wstring& path) {
    UsageSnapshot snap;
    JVal root;
    if (!LoadJsonFile(path, root)) return snap;
    snap.fileOk = true;
    snap.claude = ReadService(root, L"claude", true);
    snap.antigravity = ReadService(root, L"antigravity", false);
    return snap;
}

// --------------------------------------------------------------------------
// Formato de texto
// --------------------------------------------------------------------------

static std::wstring FormatDuration(long long secs) {
    if (secs <= 0) return L"ya";
    long long mins = (secs + 59) / 60;
    wchar_t buf[32];
    if (mins < 60) swprintf(buf, 32, L"%lldm", mins);
    else if (mins < 24 * 60) swprintf(buf, 32, L"%lldh %02lldm", mins / 60, mins % 60);
    else swprintf(buf, 32, L"%lldd %lldh", mins / (24 * 60), (mins / 60) % 24);
    return buf;
}

static std::wstring FormatLocalTime(long long epoch) {
    if (epoch <= 0) return L"?";
    ULONGLONG ft = ((ULONGLONG)epoch + 11644473600ULL) * 10000000ULL;
    FILETIME utc{(DWORD)ft, (DWORD)(ft >> 32)};
    SYSTEMTIME stUtc, stLocal, now;
    FileTimeToSystemTime(&utc, &stUtc);
    SystemTimeToTzSpecificLocalTime(nullptr, &stUtc, &stLocal);
    GetLocalTime(&now);
    wchar_t buf[64];
    if (stLocal.wYear == now.wYear && stLocal.wMonth == now.wMonth && stLocal.wDay == now.wDay)
        swprintf(buf, 64, L"%02d:%02d", stLocal.wHour, stLocal.wMinute);
    else
        swprintf(buf, 64, L"%02d/%02d %02d:%02d", stLocal.wDay, stLocal.wMonth, stLocal.wHour, stLocal.wMinute);
    return buf;
}

static std::wstring FormatPercent(double p) {
    wchar_t buf[16];
    swprintf(buf, 16, L"%d%%", (int)std::lround(p));
    return buf;
}

struct LineInfo {
    std::wstring text;
    double maxPercent = -1;  // -1 = sin dato
    bool stale = false;
};

static LineInfo BuildLine(const wchar_t* label, const ServiceData& d, long long now, int staleMinutes) {
    LineInfo li;
    if (!d.hasData) {
        li.text = std::wstring(label) + L" N/D";
        li.stale = true;
        return li;
    }
    // Se muestra la ventana mas gastada (la que antes limitaria el uso).
    const UsageWindow& shown =
        (d.secondary.has && d.secondary.percent > d.main.percent) ? d.secondary : d.main;
    li.text = std::wstring(label) + L" " + FormatPercent(shown.percent);
    if (shown.resetsAt > 0) li.text += L" · " + FormatDuration(shown.resetsAt - now);
    li.maxPercent = d.main.percent;
    if (d.secondary.has && d.secondary.percent > li.maxPercent) li.maxPercent = d.secondary.percent;
    for (auto& m : d.models)
        if (m.w.percent > li.maxPercent) li.maxPercent = m.w.percent;
    li.stale = d.fetchedAt <= 0 || (now - d.fetchedAt) > (long long)staleMinutes * 60;
    return li;
}

static std::wstring AgoText(long long now, long long t) {
    if (t <= 0) return L"nunca";
    long long s = now - t;
    if (s < 60) return L"hace menos de 1 min";
    return L"hace " + FormatDuration(s);
}

static std::wstring BuildTooltip(const UsageSnapshot& snap, const Settings& st, long long now) {
    if (!snap.fileOk) {
        return L"AI Usage\nNo se encuentra usage.json:\n" + st.jsonPath +
               L"\n¿Esta funcionando la tarea programada del helper?";
    }
    std::wstring t;
    if (st.showClaude) {
        const ServiceData& c = snap.claude;
        t += L"Claude\n";
        if (c.main.has) {
            t += L"  Sesion 5 h: " + FormatPercent(c.main.percent);
            if (c.main.resetsAt > 0)
                t += L" · reinicia en " + FormatDuration(c.main.resetsAt - now) + L" (" +
                     FormatLocalTime(c.main.resetsAt) + L")";
            t += L"\n";
        }
        if (c.secondary.has) {
            t += L"  Semanal: " + FormatPercent(c.secondary.percent);
            if (c.secondary.resetsAt > 0)
                t += L" · reinicia en " + FormatDuration(c.secondary.resetsAt - now) + L" (" +
                     FormatLocalTime(c.secondary.resetsAt) + L")";
            t += L"\n";
        }
        if (!c.hasData) t += L"  Sin datos\n";
        t += L"  Actualizado " + AgoText(now, c.fetchedAt) + L"\n";
        if (!c.ok && !c.error.empty()) t += L"  Aviso: " + c.error + L"\n";
    }
    if (st.showAntigravity) {
        const ServiceData& a = snap.antigravity;
        if (!t.empty()) t += L"\n";
        t += L"Antigravity\n";
        if (a.hasData) {
            if (a.models.empty()) {
                t += L"  Uso: " + FormatPercent(a.main.percent);
                if (a.main.resetsAt > 0) t += L" · reinicia en " + FormatDuration(a.main.resetsAt - now);
                t += L"\n";
            }
            for (auto& m : a.models) {
                t += L"  " + m.name + L": " + FormatPercent(m.w.percent);
                if (m.w.resetsAt > 0) t += L" · reinicia en " + FormatDuration(m.w.resetsAt - now);
                t += L"\n";
            }
            t += L"  Actualizado " + AgoText(now, a.fetchedAt) + L"\n";
        } else {
            t += L"  N/D\n";
        }
        if (!a.ok && !a.error.empty()) t += L"  Aviso: " + a.error + L"\n";
    }
    while (!t.empty() && t.back() == L'\n') t.pop_back();
    return t;
}

// --------------------------------------------------------------------------
// Ventana y dibujo
// --------------------------------------------------------------------------

#define WM_APP_SETTINGS (WM_APP + 1)
#define TIMER_REFRESH 1
#define TIMER_POSITION 2

extern "C" IMAGE_DOS_HEADER __ImageBase;
static const wchar_t kClassName[] = L"WindhawkAIUsageTaskbar";

static HANDLE g_thread = nullptr;
static std::atomic<HWND> g_hwnd{nullptr};
static ULONG_PTR g_gdiplusToken = 0;
static HWND g_tooltip = nullptr;
static std::wstring g_tooltipText;
static UsageSnapshot g_snapshot;
static std::vector<LineInfo> g_lines;
static HWND g_lastOwner = nullptr;

static Gdiplus::Color UsageColor(double pct) {
    if (pct < 0) return Gdiplus::Color(255, 190, 190, 190);
    if (pct < 60) return Gdiplus::Color(255, 74, 222, 128);   // verde
    if (pct < 85) return Gdiplus::Color(255, 251, 191, 36);   // ambar
    return Gdiplus::Color(255, 248, 113, 113);                // rojo
}

static HWND FindTaskbar() {
    return FindWindowW(L"Shell_TrayWnd", nullptr);
}

static bool ShouldHide(HWND taskbar, const RECT& tb) {
    if (!taskbar || !IsWindowVisible(taskbar)) return true;
    HMONITOR mon = MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    // Barra oculta automaticamente (casi fuera de la pantalla).
    RECT vis;
    if (!IntersectRect(&vis, &tb, &mi.rcMonitor)) return true;
    if ((vis.bottom - vis.top) < (tb.bottom - tb.top) / 2 && (vis.right - vis.left) == (tb.right - tb.left))
        return true;
    // Aplicacion a pantalla completa (juegos, videos, presentaciones): la
    // ventana activa cubre todo el monitor de la barra. (No se usa
    // SHQueryUserNotificationState porque algunos overlays invisibles lo
    // dejan en "ocupado" aunque se vea el escritorio.)
    QUERY_USER_NOTIFICATION_STATE state;
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) &&
        (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE))
        return true;
    HWND fg = GetForegroundWindow();
    if (fg && fg != taskbar && IsWindowVisible(fg) && !IsIconic(fg)) {
        wchar_t cls[64] = {};
        GetClassNameW(fg, cls, 64);
        bool shell = !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
                     !wcscmp(cls, L"Shell_SecondaryTrayWnd") || !wcscmp(cls, kClassName);
        RECT fr;
        if (!shell && MonitorFromWindow(fg, MONITOR_DEFAULTTONULL) == mon && GetWindowRect(fg, &fr) &&
            fr.left <= mi.rcMonitor.left && fr.top <= mi.rcMonitor.top && fr.right >= mi.rcMonitor.right &&
            fr.bottom >= mi.rcMonitor.bottom)
            return true;
    }
    return false;
}

static void Redraw(HWND hwnd) {
    Settings st = GetSettings();
    HWND taskbar = FindTaskbar();
    RECT tb{};
    if (!taskbar || !GetWindowRect(taskbar, &tb) || ShouldHide(taskbar, tb)) {
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    // El panel queda "por encima" de la barra al ser propiedad de ella.
    if (taskbar != g_lastOwner) {
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)taskbar);
        g_lastOwner = taskbar;
    }

    if (g_lines.empty()) {
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    UINT dpi = GetDpiForWindow(taskbar);
    if (!dpi) dpi = 96;
    float scale = dpi / 96.0f;
    int tbH = tb.bottom - tb.top;

    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font font(&family, st.fontSize * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap |
                       Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

    // Medir el texto.
    float textW = 0, lineH = 0;
    {
        HDC screen = GetDC(nullptr);
        Gdiplus::Graphics g(screen);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        for (auto& l : g_lines) {
            Gdiplus::RectF box;
            g.MeasureString(l.text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &fmt, &box);
            if (box.Width > textW) textW = box.Width;
            if (box.Height > lineH) lineH = box.Height;
        }
        ReleaseDC(nullptr, screen);
    }

    float padX = 8 * scale, padY = 3 * scale, gap = 1 * scale;
    int maxW = (int)(st.maxWidth * scale);
    int w = (int)std::ceil(textW + padX * 2);
    if (w > maxW) w = maxW;
    int contentH = (int)std::ceil(lineH * g_lines.size() + gap * (g_lines.size() - 1) + padY * 2);
    int h = contentH;
    if (h > tbH - 2) h = tbH - 2;
    if (h < 8) h = 8;

    int x;
    if (st.anchor == 0) x = tb.left + (int)(st.offsetX * scale);
    else if (st.anchor == 2) x = tb.right - (int)(st.offsetX * scale) - w;
    else x = tb.left + ((tb.right - tb.left) - w) / 2 + (int)(st.offsetX * scale);
    int y = tb.top + (tbH - h) / 2 + (int)(st.offsetY * scale);

    // Dibujo en un bitmap con transparencia.
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    {
        Gdiplus::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Gdiplus::Graphics g(&bmp);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        if (st.showBackground) {
            float r = 7 * scale;
            Gdiplus::GraphicsPath path;
            float W = (float)w - 1, H = (float)h - 1;
            path.AddArc(0.0f, 0.0f, r * 2, r * 2, 180, 90);
            path.AddArc(W - r * 2, 0.0f, r * 2, r * 2, 270, 90);
            path.AddArc(W - r * 2, H - r * 2, r * 2, r * 2, 0, 90);
            path.AddArc(0.0f, H - r * 2, r * 2, r * 2, 90, 90);
            path.CloseFigure();
            Gdiplus::SolidBrush bg(Gdiplus::Color(150, 16, 16, 20));
            g.FillPath(&bg, &path);
        } else {
            // Fondo casi invisible para que el raton (tooltip) funcione.
            Gdiplus::SolidBrush bg(Gdiplus::Color(1, 0, 0, 0));
            g.FillRectangle(&bg, 0, 0, w, h);
        }

        float totalTextH = lineH * g_lines.size() + gap * (g_lines.size() - 1);
        float ty = (h - totalTextH) / 2.0f;
        for (auto& l : g_lines) {
            Gdiplus::Color c = UsageColor(l.maxPercent);
            BYTE alpha = l.stale ? 120 : 255;
            Gdiplus::RectF box(padX, ty, (float)w - padX * 2 + 1, lineH);
            if (!st.showBackground) {
                Gdiplus::SolidBrush shadow(Gdiplus::Color(alpha * 2 / 3, 0, 0, 0));
                Gdiplus::RectF sbox = box;
                sbox.X += scale;
                sbox.Y += scale;
                g.DrawString(l.text.c_str(), -1, &font, sbox, &fmt, &shadow);
            }
            Gdiplus::SolidBrush brush(Gdiplus::Color(alpha, c.GetR(), c.GetG(), c.GetB()));
            g.DrawString(l.text.c_str(), -1, &font, box, &fmt, &brush);
            ty += lineH + gap;
        }
    }

    POINT ptDst{x, y};
    SIZE size{w, h};
    POINT ptSrc{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, screen, &ptDst, &size, mem, &ptSrc, 0, &blend, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);

    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void UpdateTooltip(HWND hwnd) {
    if (!g_tooltip) return;
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = hwnd;
    ti.uId = (UINT_PTR)hwnd;
    ti.lpszText = (LPWSTR)g_tooltipText.c_str();
    SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

static void RefreshData(HWND hwnd) {
    Settings st = GetSettings();
    g_snapshot = ReadUsage(st.jsonPath);
    long long now = (long long)time(nullptr);

    g_lines.clear();
    if (!g_snapshot.fileOk) {
        LineInfo li;
        li.text = L"IA: sin datos";
        li.stale = true;
        g_lines.push_back(li);
    } else {
        if (st.showClaude && g_snapshot.claude.enabled)
            g_lines.push_back(BuildLine(L"Claude", g_snapshot.claude, now, st.staleMinutes));
        if (st.showAntigravity && g_snapshot.antigravity.enabled)
            g_lines.push_back(BuildLine(L"AG", g_snapshot.antigravity, now, st.staleMinutes));
    }
    g_tooltipText = BuildTooltip(g_snapshot, st, now);
    UpdateTooltip(hwnd);
    Redraw(hwnd);
}

static void CreateTooltip(HWND hwnd) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr,
                                (HINSTANCE)&__ImageBase, nullptr);
    if (!g_tooltip) return;
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = hwnd;
    ti.uId = (UINT_PTR)hwnd;
    ti.lpszText = (LPWSTR)L"";
    SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, 600);
    SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            CreateTooltip(hwnd);
            Settings st = GetSettings();
            SetTimer(hwnd, TIMER_REFRESH, st.refreshSeconds * 1000, nullptr);
            SetTimer(hwnd, TIMER_POSITION, 1000, nullptr);
            return 0;
        }
        case WM_TIMER:
            if (wParam == TIMER_REFRESH) RefreshData(hwnd);
            else if (wParam == TIMER_POSITION) Redraw(hwnd);
            return 0;
        case WM_APP_SETTINGS: {
            Settings st = GetSettings();
            SetTimer(hwnd, TIMER_REFRESH, st.refreshSeconds * 1000, nullptr);
            RefreshData(hwnd);
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
        case WM_DPICHANGED:
            Redraw(hwnd);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, TIMER_REFRESH);
            KillTimer(hwnd, TIMER_POSITION);
            if (g_tooltip) {
                DestroyWindow(g_tooltip);
                g_tooltip = nullptr;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI UiThread(LPVOID) {
    HINSTANCE inst = (HINSTANCE)&__ImageBase;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kClassName,
                                L"AI Usage", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        Wh_Log(L"No se pudo crear la ventana (%lu)", GetLastError());
        UnregisterClassW(kClassName, inst);
        return 1;
    }
    g_hwnd = hwnd;
    RefreshData(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_hwnd = nullptr;
    g_lastOwner = nullptr;
    UnregisterClassW(kClassName, inst);
    return 0;
}

// --------------------------------------------------------------------------
// Entrada de Windhawk
// --------------------------------------------------------------------------

BOOL Wh_ModInit() {
    Wh_Log(L"AI Usage: iniciando");
    LoadSettings();
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) != Gdiplus::Ok) {
        Wh_Log(L"No se pudo iniciar GDI+");
        return FALSE;
    }
    g_thread = CreateThread(nullptr, 0, UiThread, nullptr, 0, nullptr);
    return g_thread != nullptr;
}

void Wh_ModUninit() {
    Wh_Log(L"AI Usage: cerrando");
    HWND hwnd = g_hwnd;
    if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (g_thread) {
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_gdiplusToken) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
    }
}

void Wh_ModSettingsChanged() {
    LoadSettings();
    HWND hwnd = g_hwnd;
    if (hwnd) PostMessageW(hwnd, WM_APP_SETTINGS, 0, 0);
}
