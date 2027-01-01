#include <windows.h>

#include <dwmapi.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdatomic.h>
#include <stdint.h>

#define WAKE_PIPE_BYTES 4096
#define PANE_STYLE (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)

typedef struct { float x, y, w, h; } Frame;
typedef struct { float px, py; uint32_t held; Frame frame, area; } FloatFacts;
typedef struct { int pane; HWND found; } Hunt;

static _Atomic DWORD screen_thread;
static atomic_int rung;
static _Atomic(HWND) pane;

static BOOL CALLBACK look_at(HWND w, LPARAM raw) {
    Hunt *hunt = (Hunt *)raw;
    LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE);
    LONG_PTR extra = GetWindowLongPtrW(w, GWL_EXSTYLE);
    int is_pane = (extra & PANE_STYLE) == PANE_STYLE;
    int is_main = !is_pane && (style & WS_CAPTION) == WS_CAPTION;
    if (!(hunt->pane ? is_pane : is_main) || !(style & WS_VISIBLE)) return TRUE;
    hunt->found = w;
    return FALSE;
}

static HWND find_window(int want_pane) {
    Hunt hunt = { want_pane, NULL };
    DWORD thread = atomic_load(&screen_thread);
    if (thread) EnumThreadWindows(thread, look_at, (LPARAM)&hunt);
    return hunt.found;
}

static int can_be_seen(HWND w) {
    DWORD cloaked = 0;
    if (!w || IsIconic(w)) return 0;
    return FAILED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked == 0;
}

static unsigned __stdcall pass_rings_on(void *raw) {
    int from = (int)(intptr_t)raw;
    char bytes[64];
    while (_read(from, bytes, sizeof(bytes)) > 0) {
        if (!atomic_exchange(&rung, 1)) PostThreadMessageW(atomic_load(&screen_thread), WM_NULL, 0, 0);
    }
    _close(from);
    return 0;
}

int bym_glass_bell(void) {
    MSG none;
    int ends[2];
    PeekMessageW(&none, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    atomic_store(&screen_thread, GetCurrentThreadId());
    if (_pipe(ends, WAKE_PIPE_BYTES, _O_BINARY | _O_NOINHERIT) != 0) return -1;
    uintptr_t thread = _beginthreadex(NULL, 0, pass_rings_on, (void *)(intptr_t)ends[0], 0, NULL);
    if (!thread) return -1;
    CloseHandle((HANDLE)thread);
    return ends[1];
}

int bym_glass_rung(void) { return atomic_exchange(&rung, 0); }

void bym_glass_settle(void) {}

void bym_glass_keep_title_bar(void) {}

void bym_glass_look_again(void) {}

int bym_glass_main_seen(void) { return can_be_seen(find_window(0)); }

int bym_glass_seen(void) { return bym_glass_main_seen() || can_be_seen(find_window(1)); }

int bym_glass_calm(void) {
    BOOL moves = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &moves, 0);
    return !moves;
}

void bym_glass_float_dress(void) {
    HWND w = find_window(1);
    DWORD corners = DWMWCP_ROUND;
    atomic_store(&pane, w);
    if (w) DwmSetWindowAttribute(w, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
}

static float scale_of(HWND w) {
    UINT dpi = GetDpiForWindow(w);
    return dpi ? (float)dpi / 96.0f : 1.0f;
}

static Frame frame_of(RECT r, float scale) {
    return (Frame){ (float)r.left / scale, (float)-r.bottom / scale, (float)(r.right - r.left) / scale, (float)(r.bottom - r.top) / scale };
}

int bym_glass_float_look(FloatFacts *out) {
    HWND w = atomic_load(&pane);
    POINT at;
    RECT r;
    MONITORINFO screen = { .cbSize = sizeof(screen) };
    if (!out || !w || !GetWindowRect(w, &r) || !GetCursorPos(&at)) return 0;
    if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &screen)) return 0;
    float scale = scale_of(w);
    int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    out->px = (float)at.x / scale;
    out->py = (float)-at.y / scale;
    out->held = (GetAsyncKeyState(button) & 0x8000) != 0;
    out->frame = frame_of(r, scale);
    out->area = frame_of(screen.rcWork, scale);
    return 1;
}

static int pixels(float points, float scale) {
    float at = points * scale;
    return (int)(at < 0 ? at - 0.5f : at + 0.5f);
}

void bym_glass_float_place(float x, float y, float wide, float high) {
    HWND w = atomic_load(&pane);
    if (!w || !IsWindow(w)) return;
    float scale = scale_of(w);
    SetWindowPos(w, NULL, pixels(x, scale), pixels(-(y + high), scale), pixels(wide, scale), pixels(high, scale), SWP_NOZORDER | SWP_NOACTIVATE);
}

void bym_glass_float_home(void) {
    HWND w = find_window(0);
    if (!w) return;
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}
