/*
 * Crazy Taxi - static recompilation host.
 *
 * A 32-bit host on pcrecomp's runtime/native32 (the native bridge, callbacks
 * and machine lock; see its header). Every import goes to the real DLL --
 * Direct3D 8, DirectSound, DirectInput 8, winmm -- so what is
 * here is only what is specific to this game: where the image goes, the
 * command line, the calls that reach outside the game, muting, and the fault
 * report. Taken from the HotD2 host (hotd2-recomp src/runtime/host.c).
 *
 * Linked at /BASE:0x60000000 (CMakeLists.txt) so the guest's
 * image is free when main() maps the image.
 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native32.h"
#include "recomp_trace.h"
#include "present/present.h"
#include "pad.h"

extern const uint32_t ct_entry_va;  /* recomp_dispatch.c */

#define IMAGE_BASE 0x00400000u
#define ARG(n) MEM32(g_esp + 4 + 4 * (n))

static DWORD g_watchdog_s;
static int   g_headless;
static int   g_fullscreen;   /* --exclusive: the original's own fullscreen; no always-active window */

/* ---- the remaster's display (README "What the remaster adds") ---------------
 * The game draws at g_rw x g_rh: the window's own size (resolution=window,
 * the default) or a fixed one (--res WxH), in a resizable window or
 * borderless fullscreen. The window is pcrecomp's shared presenter's
 * (present_attach: its F10 menu, F11 and Alt+Enter, its place, the ini, the
 * pad), drawn by the game's own Direct3D 8 device. --classic is the
 * original: 640x480, 4:3, and none of what follows. */
static int g_remaster = 1;       /* 0: --classic */
static int g_res_fixed;          /* --res WxH: the render size is that, whatever the window */
static int g_rw = 640, g_rh = 480;   /* the render size: the back buffer, the game's 0x4F3104/8 */
static int g_win_w, g_win_h;     /* the window's first client size */
static int g_vsync;              /* --vsync 1: presents wait for the display */
/* The game's frames a second. It paces itself (sub_0040B0C0) to a frame
 * budget, 0x4C1308: the PC port's 0.02 s, 50 a second. Its clocks count in
 * 60ths of a second, a frame each (the arcade's and the Dreamcast's 60 a
 * second), so at 50 the countdown took 1.2 s a second. The remaster runs it
 * at 60 ([crazytaxi] rate, --rate 50|60; --classic: 50). */
static int g_rate = 60;
static volatile LONG g_pending_w, g_pending_h;   /* a new render size, for the next device reset */

/* --shot S FILE: game frame S*50, read from the back buffer in Present
 * (hook_Present), as a .bmp. --shot can be given more than once. A frame
 * count is printed every five seconds. */
volatile LONG g_frames;   /* frames presented */
/* The game's own frames, drawn or not (it skips drawing when it falls
 * behind, not its logic). Counted at each frame's device test
 * (hook_TestCooperativeLevel); --shot, --key and --pad count on them, S
 * meaning frame S*50 whatever the rate (the PC original's second), so a
 * script plays the same frames at 50 or 60 a second. Loading stalls them, so
 * a script survives a slow disk. */
volatile LONG g_ticks;
static DWORD g_first_frame_ms;   /* GetTickCount at the first present: shots say the real time */
static DWORD g_shot_s[8];
static char  g_shot_file[8][MAX_PATH];
static int   g_shots, g_shot_next;
static volatile LONG g_shot_due;
static DWORD WINAPI shot_thread(LPVOID unused) {
    (void)unused;
    for (int i = 0; i < g_shots; i++) {
        while (g_ticks < (LONG)g_shot_s[i] * 50) Sleep(10);
        InterlockedExchange(&g_shot_due, 1);
        while (g_shot_due) Sleep(10);
    }
    return 0;
}

/* Writes a locked X8R8G8B8 surface as a 24-bit .bmp. */
static void write_bmp(const char* path, const uint8_t* px, int pitch, int w, int h) {
    DWORD stride = ((DWORD)w * 3 + 3) & ~3u, size = stride * h;
    BITMAPINFOHEADER bh = { sizeof bh, w, h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof bh + size, 0, 0, sizeof fh + sizeof bh };
    uint8_t* row = calloc(1, stride);
    FILE* f = fopen(path, "wb");
    if (!f || !row) { free(row); if (f) fclose(f); return; }
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&bh, sizeof bh, 1, f);
    for (int y = h - 1; y >= 0; y--) {
        const uint8_t* src = px + (size_t)y * pitch;
        for (int x = 0; x < w; x++) memcpy(row + x * 3, src + x * 4, 3);
        fwrite(row, stride, 1, f);
    }
    fclose(f);
    free(row);
}

/* ---- the process is the host, the module is the guest ----------------------
 * GetModuleHandleA(NULL) and GetModuleFileNameA(NULL) would name the host;
 * the game finds its own folder through them. */
static char g_guest_exe[MAX_PATH], g_guest_cmdline[MAX_PATH + 512];

static void shim_GetModuleHandleA(void) {
    g_eax = ARG(0) ? (uint32_t)(uintptr_t)GetModuleHandleA((LPCSTR)(uintptr_t)ARG(0)) : IMAGE_BASE;
    g_esp += 4 + 1 * 4;
}

static void shim_GetModuleFileNameA(void) {
    uint32_t h = ARG(0), size = ARG(2);
    char* out = (char*)(uintptr_t)ARG(1);
    if (h == 0 || h == IMAGE_BASE) {
        uint32_t n = (uint32_t)strlen(g_guest_exe);
        if (size) {
            uint32_t k = n < size ? n : size - 1;
            memcpy(out, g_guest_exe, k);
            out[k] = 0;
            n = k;
        }
        g_eax = n;
    } else {
        g_eax = GetModuleFileNameA((HMODULE)(uintptr_t)h, out, size);
    }
    g_esp += 4 + 3 * 4;
}

static void shim_GetCommandLineA(void) {
    g_eax = (uint32_t)(uintptr_t)g_guest_cmdline;
    g_esp += 4;
}

/* A shim runs holding the machine, and a window call can wait on another
 * thread answering messages: run it with the machine let go. */
#define UNLOCKED(call) do { uint32_t esp_ = g_esp; mach_leave(); \
    call; DWORD err_ = GetLastError(); mach_enter(); \
    g_esp = esp_; SetLastError(err_); } while (0)

static void shim_MessageBoxA(void) {
    const char* text = ARG(1) ? (const char*)(uintptr_t)ARG(1) : "";
    const char* cap = ARG(2) ? (const char*)(uintptr_t)ARG(2) : "";
    printf("[host] MessageBoxA \"%s\": %s\n", cap, text);
    if (g_headless) {
        uint32_t b = ARG(3) & MB_TYPEMASK;
        g_eax = (b == MB_YESNO || b == MB_YESNOCANCEL) ? IDNO
              : (b == MB_RETRYCANCEL || b == MB_OKCANCEL) ? IDCANCEL
              : b == MB_ABORTRETRYIGNORE ? IDABORT : IDOK;
    } else {
        HWND w = (HWND)(uintptr_t)ARG(0);
        UINT type = ARG(3);
        int r;
        UNLOCKED(r = MessageBoxA(w, text, cap, type));
        g_eax = r;
    }
    g_esp += 4 + 4 * 4;
}

static void shim_OutputDebugStringA(void) {
    if (ARG(0)) printf("[dbg] %s", (const char*)(uintptr_t)ARG(0));
    g_esp += 4 + 1 * 4;
}

static void record_finish(void);

/* The game ends itself with ExitProcess, which skips the host's way out. */
static void shim_ExitProcess(void) {
    UINT code = ARG(0);
    printf("[host] ExitProcess(%u) from sub_%08X\n", code, g_cur_func);
    recomp_trace_flush();
    record_finish();
    ExitProcess(code);
}

/* ---- the CD ------------------------------------------------------------------
 * The game checks for its CD in a real CD-ROM drive: your disc, or your disc
 * image mounted. The host only finds that drive (CD_DRIVE=E, or the first
 * CD-ROM drive with CRAZY_TAXI_PC.EXE on it) and reads its files from the game folder. */
static char g_game_dir[MAX_PATH];
static char g_cd = 0;

static const char* cd_path(const char* in, char* out, size_t n) {
    if (in && g_cd && (in[0] & ~0x20) == g_cd && in[1] == ':') {
        const char* rest = in + 2;
        while (*rest == '\\' || *rest == '/') rest++;
        _snprintf(out, n - 1, "%s\\%s", g_game_dir, rest);
        out[n - 1] = 0;
        return out;
    }
    return in;
}

static void cd_pick(const char* game_dir) {
    char env[8], root[] = "?:\\", probe[MAX_PATH];
    lstrcpynA(g_game_dir, game_dir, MAX_PATH);
    if (GetEnvironmentVariableA("CD_DRIVE", env, sizeof env)) g_cd = (char)(env[0] & ~0x20);
    for (char c = 'D'; c <= 'Z' && !g_cd; c++) {
        root[0] = c;
        _snprintf(probe, sizeof probe, "%sCRAZY_TAXI_PC.EXE", root);
        if (GetDriveTypeA(root) == DRIVE_CDROM && GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) g_cd = c;
    }
    if (g_cd) printf("  CD drive: %c: (files read from %s)\n", g_cd, g_game_dir);
    else printf("  no disc found: put the CD in the drive or mount your disc image (or set CD_DRIVE)\n");
}

/* The game's file opens, logged: the milestones a run is read by. */
static void shim_CreateFileA(void) {
    char buf[MAX_PATH * 2];
    const char* name = cd_path((const char*)(uintptr_t)ARG(0), buf, sizeof buf);
    g_eax = (uint32_t)(uintptr_t)CreateFileA(name, ARG(1), ARG(2), (LPSECURITY_ATTRIBUTES)(uintptr_t)ARG(3),
                                             ARG(4), ARG(5), (HANDLE)(uintptr_t)ARG(6));
    printf("[host] open %s -> %s\n", name ? name : "(null)",
           g_eax == (uint32_t)(uintptr_t)INVALID_HANDLE_VALUE ? "missing" : "ok");
    g_esp += 4 + 7 * 4;
}

/* A C++ throw, logged: the object's type and first words (D3DX's carry an
 * HRESULT), then raised for real so the lifted handlers see it. */
static void shim_RaiseException(void) {
    DWORD code = ARG(0), flags = ARG(1), n = ARG(2);
    const ULONG_PTR* a = (const ULONG_PTR*)(uintptr_t)ARG(3);
    if (code == 0xE06D7363u && n >= 3) {
        const uint32_t* obj = (const uint32_t*)a[1];
        const uint32_t* ti = (const uint32_t*)a[2];
        const uint32_t* cta = ti ? (const uint32_t*)(uintptr_t)ti[3] : NULL;
        const uint32_t* ct = cta && cta[0] ? (const uint32_t*)(uintptr_t)cta[1] : NULL;
        const char* name = ct ? (const char*)(uintptr_t)(ct[1] + 8) : "?";
        printf("[throw] %s from sub_%08X: %08X %08X %08X %08X\n", name, g_cur_func,
               obj ? obj[0] : 0, obj ? obj[1] : 0, obj ? obj[2] : 0, obj ? obj[3] : 0);
        if (obj && !IsBadStringPtrA((LPCSTR)obj, 300) && ((const char*)obj)[0] >= ' ')
            printf("[throw]   \"%.300s\"\n", (const char*)obj);
        else if (obj && obj[1] > 0x400000 && obj[1] < 0x10000000 && !IsBadStringPtrA((LPCSTR)(uintptr_t)obj[1], 200))
            printf("[throw]   \"%s\"\n", (const char*)(uintptr_t)obj[1]);
        recomp_dump_trace("throw");
    }
    UNLOCKED(RaiseException(code, flags, n, a));
    g_esp += 4 + 4 * 4;
}

/* Fullscreen flips fail unless the game's window is in front; started from a
 * console it is not, so it is brought forward when shown. */
static void shim_ShowWindow(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    int cmd = (int)ARG(1);
    printf("[host] ShowWindow %p %d from sub_%08X\n", (void*)w, cmd, g_cur_func);
    BOOL r;
    /* Windows refuses SetForegroundWindow to a process started in the
     * background; a tapped Alt lifts the lock (the usual workaround). */
    UNLOCKED(r = ShowWindow(w, cmd);
             if (cmd != SW_HIDE && !g_headless && g_fullscreen) {
                 keybd_event(VK_MENU, 0, 0, 0);
                 SetForegroundWindow(w);
                 keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
             });
    g_eax = r;
    g_esp += 4 + 2 * 4;
}

/* The game pauses (draws nothing) while its window is inactive. Windowed, it
 * is told it is always active, as HotD 1's online play does. */
static WNDPROC g_game_proc;
static HWND g_game_wnd;      /* the game's window, when windowed */
static void window_size_changed(HWND w, int moving);
static void apply_size(void);
static int g_sizing;         /* inside a drag of the window's edge */

/* Under the presenter's procedure (present_attach), which takes F10, F11 and
 * Alt+Enter: the window's size, followed by the game's. */
static LRESULT CALLBACK host_wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_ACTIVATEAPP: case WM_NCACTIVATE: w = TRUE; break;
    case WM_ACTIVATE: w = MAKEWPARAM(WA_ACTIVE, HIWORD(w)); break;
    case WM_KILLFOCUS: return 0;
    }
    if (g_remaster) switch (m) {
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)l)->ptMinTrackSize.x = 320, ((MINMAXINFO*)l)->ptMinTrackSize.y = 240;
        return 0;
    case WM_ENTERSIZEMOVE: g_sizing = 1; break;
    case WM_EXITSIZEMOVE: g_sizing = 0; window_size_changed(h, 0); break;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) window_size_changed(h, g_sizing);
        break;
    case WM_ERASEBKGND: {   /* the bars beside a fixed size's picture */
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)w, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        return 1;
    }
    }
    return CallWindowProcA(g_game_proc, h, m, w, l);
}

static void shim_CreateWindowExA(void) {
    uint32_t a[12];
    for (int i = 0; i < 12; i++) a[i] = ARG(i);
    if (g_headless) a[3] &= ~WS_VISIBLE;
    printf("[host] CreateWindowExA \"%s\" style %08X at %d,%d %dx%d parent %08X\n",
           a[2] ? (const char*)(uintptr_t)a[2] : "", a[3], a[4], a[5], a[6], a[7], a[8]);
    HWND h;
    UNLOCKED(h = CreateWindowExA(a[0], (LPCSTR)(uintptr_t)a[1], (LPCSTR)(uintptr_t)a[2], a[3],
                                 a[4], a[5], a[6], a[7], (HWND)(uintptr_t)a[8],
                                 (HMENU)(uintptr_t)a[9], (HINSTANCE)(uintptr_t)a[10], (LPVOID)(uintptr_t)a[11]));
    DWORD err = h ? 0 : GetLastError();
    if (h && !a[8] && !g_game_proc && !g_fullscreen) {
        /* The game's procedure is guest code: Windows' call to it faults on
         * the non-executable page and native32 runs the lifted body. */
        g_game_proc = (WNDPROC)SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)host_wndproc);
        g_game_wnd = h;
        PostMessageA(h, WM_ACTIVATEAPP, TRUE, 0);
    }
    SetLastError(err);
    g_eax = (uint32_t)(uintptr_t)h;
    g_esp += 4 + 12 * 4;
}

/* Before its main loop the game waits in GetMessage until its window is in
 * front (sub_0040A730), and minimizes it meanwhile. Windowed, it always is. */
static void shim_GetForegroundWindow(void) {
    g_eax = (uint32_t)(uintptr_t)(g_game_wnd ? g_game_wnd : GetForegroundWindow());
    g_esp += 4;
}

/* DirectInput checks the instance handle; the game passes its own image base,
 * which Windows never loaded. The host's stands in. */
static void* vt_hook(void** vt, int n, void* fn);

/* The game takes its devices foreground-only and retries Acquire until it
 * works (sub_00421CB0), which never happens while another window is in
 * front: devices are made background, non-exclusive.
 * IDirectInput8::CreateDevice is slot 3, the device's SetCooperativeLevel 13. */
typedef HRESULT (WINAPI *coop_t)(void*, HWND, DWORD);
typedef HRESULT (WINAPI *di_create_dev_t)(void*, const GUID*, void**, void*);
static coop_t g_coop;
static di_create_dev_t g_di_create_dev;
static HRESULT WINAPI hook_SetCooperativeLevel(void* dev, HWND w, DWORD flags) {
    if (!g_fullscreen) flags = 0x8 | 0x2;   /* DISCL_BACKGROUND | DISCL_NONEXCLUSIVE */
    return g_coop(dev, w, flags);
}
/* --key S DIK MS: at S seconds of game time (frame S*50: loading
 * stalls the clock), the keyboard reads key DIK
 * (a DIK_ scan code) held for MS ms of game time, for scripted test runs.
 * The game reads the keyboard with GetDeviceState (slot 9), whose answer
 * the host ORs it into; every device of a DirectInput 8 shares one vtable,
 * so the keyboard is told apart by the device pointer. The game's keys (its
 * table at 0x006524F0): Enter start and pause, A decide, the arrows drive
 * (Up accelerates, Down brakes). */
typedef HRESULT (WINAPI *state_t)(void*, DWORD, void*);
static state_t g_get_state;
static void*   g_kbd;
static struct { DWORD at, ms; int dik; } g_keys[1024];
static int     g_nkeys;
static volatile uint8_t g_held[256];
static void key_set(int dik, int down) {
    g_held[dik] = down ? 0x80 : 0;
    printf("[key] %02X %s\n", dik, down ? "down" : "up");
}
/* --post S VK: at game second S, a key pressed and let go at the game's
 * window as window messages (the presenter's keys: F11, Alt+Enter). */
static struct { DWORD at; int vk; } g_posts[16];
static int g_nposts;
static DWORD WINAPI key_thread(LPVOID unused) {
    (void)unused;
    for (DWORD now = 0; ; now = (DWORD)g_ticks * 20) {
        int left = 0;
        for (int i = 0; i < g_nkeys; i++) {
            if (g_keys[i].dik < 0) continue;
            left = 1;
            if (now >= g_keys[i].at + g_keys[i].ms) { key_set(g_keys[i].dik, 0); g_keys[i].dik = -1; }
            else if (now >= g_keys[i].at && !g_held[g_keys[i].dik]) key_set(g_keys[i].dik, 1);
        }
        for (int i = 0; i < g_nposts; i++) {
            if (!g_posts[i].vk) continue;
            left = 1;
            if (now < g_posts[i].at || !g_game_wnd) continue;
            printf("[post] tick %ld: key %02X\n", g_ticks, g_posts[i].vk);
            PostMessageA(g_game_wnd, WM_KEYDOWN, (WPARAM)g_posts[i].vk, 1);
            PostMessageA(g_game_wnd, WM_KEYUP, (WPARAM)g_posts[i].vk, (LPARAM)0xC0000001u);
            g_posts[i].vk = 0;
        }
        if (!left) return 0;
        Sleep(5);
    }
}
static HRESULT WINAPI hook_GetDeviceState(void* dev, DWORD cb, void* out) {
    HRESULT hr = g_get_state(dev, cb, out);
    if (dev == g_kbd && out) {
        if (hr != 0) memset(out, 0, cb), hr = 0;
        for (DWORD i = 0; i < cb && i < 256; i++) ((uint8_t*)out)[i] |= g_held[i];
        ct_pad_keys(out, cb);   /* the Xbox pad's buttons, as the game's keys (pad.c) */
    }
    return hr;
}
static HRESULT WINAPI hook_DI_CreateDevice(void* di, const GUID* g, void** out, void* outer) {
    static const GUID kbd = { 0x6f1d2b61, 0xd5a0, 0x11cf, { 0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
    HRESULT hr = g_di_create_dev(di, g, out, outer);
    printf("[dinput] CreateDevice %08lX -> %08lX%s\n", g->Data1, hr, !memcmp(g, &kbd, sizeof kbd) ? " (keyboard)" : "");
    if (hr == 0 && *out) {
        void** vt = **(void****)out;
        if (!memcmp(g, &kbd, sizeof kbd)) g_kbd = *out;
        if (vt[13] != (void*)hook_SetCooperativeLevel) g_coop = (coop_t)vt_hook(vt, 13, hook_SetCooperativeLevel);
        if (vt[9] != (void*)hook_GetDeviceState) g_get_state = (state_t)vt_hook(vt, 9, hook_GetDeviceState);
    }
    return hr;
}

static void shim_DirectInput8Create(void) {
    typedef HRESULT (WINAPI *create_t)(HINSTANCE, DWORD, const GUID*, void**, void*);
    static create_t create;
    if (!create) create = (create_t)GetProcAddress(LoadLibraryA("dinput8.dll"), "DirectInput8Create");
    uint32_t ver = ARG(1), iid = ARG(2), out = ARG(3), outer = ARG(4);
    HRESULT hr;
    UNLOCKED(hr = create(GetModuleHandleA(NULL), ver, (const GUID*)(uintptr_t)iid,
                         (void**)(uintptr_t)out, (void*)(uintptr_t)outer));
    if (hr == 0 && MEM32(out)) {
        void** vt = **(void****)(uintptr_t)out;
        if (vt[3] != (void*)hook_DI_CreateDevice) g_di_create_dev = (di_create_dev_t)vt_hook(vt, 3, hook_DI_CreateDevice);
    }
    g_eax = (uint32_t)hr;
    g_esp += 4 + 5 * 4;
}

/* ---- Direct3D 8 ---------------------------------------------------------------
 * The game asks for a fullscreen device. Unless --exclusive it gets a
 * windowed one in the desktop's format: IDirect3D8's CreateDevice (vtable
 * slot 15) is replaced in the real object, and the device's Reset (14) and
 * Present (15). The remaster's size and window are set here too:
 * TestCooperativeLevel (3) asks the game for a device reset when the window
 * takes a new size, so the game's own reset path (sub_0040A3C0) makes
 * everything again at that size, and SetTransform (37) widens its 4:3
 * projection (Hor+). */
typedef struct {
    UINT w, h, fmt, count, ms, swap; HWND wnd; BOOL windowed, autods; UINT dsfmt, flags, refresh, interval;
} pp8_t;
typedef HRESULT (WINAPI *create_dev_t)(void*, UINT, UINT, HWND, DWORD, pp8_t*, void**);
typedef HRESULT (WINAPI *mode_t)(void*, UINT, UINT*);
typedef HRESULT (WINAPI *reset_t)(void*, pp8_t*);
typedef HRESULT (WINAPI *test_coop_t)(void*);
typedef HRESULT (WINAPI *set_transform_t)(void*, UINT, const float*);
static create_dev_t g_create_dev;
static reset_t g_reset;
static test_coop_t g_test_coop;
static set_transform_t g_set_transform;
static void* g_d3d;
static void* g_dev;
static int g_placed;         /* the window has had its first place */
static const char* g_record; /* --record out.mp4 */

/* The window, the first time the device is made: its first client size
 * (g_win_w x g_win_h; the presenter puts it back where it last was, or
 * fullscreen), then the presenter's. At resolution=window the game draws at
 * whatever size that leaves it. */
static void window_attach(HWND w) {
    RECT r = { 0, 0, g_win_w, g_win_h };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowLongA(w, GWL_STYLE, WS_OVERLAPPEDWINDOW | (g_headless ? 0 : WS_VISIBLE));
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_FRAMECHANGED);
    present_attach(w);
    if (GetClientRect(w, &r) && !g_res_fixed && r.right >= 64 && r.bottom >= 64)
        g_rw = r.right, g_rh = r.bottom;
    apply_size();
    printf("[remaster] the window: %dx%d, the game at %dx%d\n", (int)r.right, (int)r.bottom, g_rw, g_rh);
}

/* The window took a new size: at resolution=window the game draws at it
 * from the next device reset. While its edge is dragged the picture is
 * scaled, and the reset waits for the drag to end. */
static void window_size_changed(HWND w, int moving) {
    RECT r;
    if (!g_dev || g_res_fixed || moving || IsIconic(w) || !GetClientRect(w, &r)) return;
    if (r.right < 64 || r.bottom < 64 || (r.right == g_rw && r.bottom == g_rh)) return;
    InterlockedExchange(&g_pending_h, r.bottom);
    InterlockedExchange(&g_pending_w, r.right);
}

/* ---- the game's size, its 2D and its HUD (run_lift.py PATCHES call these) ----
 * The game sets up for 0x4F3104 x 0x4F3108 (its viewport, its 2D's
 * orthographic projection, its render targets) and lays its 2D out in
 * 640x480, scaled by 0x5BBC08 (width / 640) as each sprite's vertices are
 * built (sub_00428E30). The remaster: the real size, a scale of the height /
 * 480 (the width / 640 when narrower than 4:3), and each sprite moved where
 * the 4:3 layout anchors it: the left third to the left edge, the right
 * third to the right edge, the middle and anything as wide as the screen
 * centered. A frame with a full-width picture in it (a menu, a title, a
 * loading screen) keeps everything centered, so a menu stays on its
 * background. */
static float g_s2d = 1, g_off2d = 0.5f;   /* the 2D scale; TAXI.CFG's 2D vertex offset */
static int g_menu_now, g_menu_last;      /* a full-width sprite this frame, and the last */

static void apply_size(void) {
    MEM32(0x004F3104u) = (uint32_t)g_rw, MEM32(0x004F3108u) = (uint32_t)g_rh;
    g_s2d = fminf((float)g_rw / 640, (float)g_rh / 480);
    MEMF(0x005BBC08u) = g_s2d;
    MEMF(0x004F30ECu) = g_off2d * g_s2d;
}
void ct_game_res(void) {
    if (g_remaster) MEM32(0x004F3104u) = (uint32_t)g_rw, MEM32(0x004F3108u) = (uint32_t)g_rh;
}
void ct_2d_scale(void) {
    if (!g_remaster) return;
    g_off2d = MEMF(0x004F30ECu) / ((float)g_rw / 640);   /* the game scaled TAXI.CFG's by width / 640 */
    apply_size();
    printf("[remaster] %dx%d, 2D scale %.3f\n", g_rw, g_rh, g_s2d);
}
/* Where a quad whose layout x is at c goes: the move right. */
static float anchor_dx(float c) {
    float ex = g_rw - 640 * g_s2d;
    if (MEM32(0x00A575A8u) != 1 || g_menu_now || g_menu_last) return ex / 2;   /* not in a run: all centered */
    return c < 640.0f / 3 ? 0 : c > 1280.0f / 3 ? ex : ex / 2;
}

/* --sprites S N: every sprite, glyph and projected point of N game frames
 * from game second S, for working out the HUD. */
static LONG g_spr_from, g_spr_to;
static int spr_log(void) { return g_ticks >= g_spr_from && g_ticks < g_spr_to; }
void ct_projected(uint32_t out) {   /* sub_00423110: a 3D point in the 640x480 layout */
    if (spr_log()) printf("[proj] tick %ld: %.1f, %.1f\n", g_ticks, MEMF(out), MEMF(out + 4));
}
static void move_quad(uint32_t at, float dx) {   /* 4 vertices of 11 floats: x, y, ... */
    float* v = (float*)(uintptr_t)(0x006638B4u + at), dy = (g_rh - 480 * g_s2d) / 2;
    for (int i = 0; i < 4; i++) v[11 * i] += dx, v[11 * i + 1] += dy;
}
static int room_beside(void) {
    return g_remaster && (g_rw - 640 * g_s2d >= 0.5f || g_rh - 480 * g_s2d >= 0.5f);
}
/* A sprite (sub_00428E30; edi: its first vertex's offset in the vertex list
 * at 0x6638B4). One drawn at a scale of 1 (0x5BBC08 set so around the call)
 * is in pixels already, and stays. */
void ct_sprite(uint32_t esi, uint32_t edi) {
    if (!room_beside() || MEMF(0x005BBC08u) != g_s2d) return;
    float* v = (float*)(uintptr_t)(0x006638B4u + edi);
    float lo = v[0], hi = v[0], top = v[1], bot = v[1];
    for (int i = 1; i < 4; i++)
        lo = fminf(lo, v[11 * i]), hi = fmaxf(hi, v[11 * i]), top = fminf(top, v[11 * i + 1]), bot = fmaxf(bot, v[11 * i + 1]);
    lo /= g_s2d, hi /= g_s2d;
    if (hi - lo >= 600) g_menu_now = 1;
    if (spr_log())
        printf("[sprite] tick %ld: rec %08X tex %u at %.1f,%.1f flags %X: x %.0f..%.0f y %.0f..%.0f\n", g_ticks, esi,
               MEM32(esi), MEMF(esi + 4), MEMF(esi + 8), MEM32(esi + 0x34), lo, hi, top / g_s2d, bot / g_s2d);
    move_quad(edi, anchor_dx((lo + hi) / 2));
}
/* A glyph of text (sub_00465780: one a call, at the pen 0xAA77C0, 0xAA77C4,
 * in layout units; eax: its vertices' offset). A string's glyphs all move as
 * its first one does, by where that one starts: a glyph further along the
 * same line, not far past the last, is the same string. */
void ct_glyph(uint32_t eax) {
    static float px = -1e9f, py, dx;
    float x = MEMF(0x00AA77C0u), y = MEMF(0x00AA77C4u);
    if (!room_beside()) return;
    if (y != py || x < px || x - px > 48) {
        dx = anchor_dx(x);
        if (spr_log()) printf("[glyph] tick %ld: a string at %.1f, %.1f\n", g_ticks, x, y);
    }
    px = x, py = y;
    move_quad(eax, dx);
}

/* Fullscreen parameters made windowed, in the desktop's format; the
 * remaster's at its size, presented by copy (so a fixed size can be scaled
 * into the window, letterboxed) and with vsync if asked. */
static void windowed(pp8_t* pp, HWND focus) {
    if (g_shots || g_record) pp->flags |= 1;   /* D3DPRESENTFLAG_LOCKABLE_BACKBUFFER, for --shot, --record */
    if (g_fullscreen || (pp->windowed && !g_remaster)) return;
    UINT mode[4];   /* D3DDISPLAYMODE: w, h, refresh, format */
    ((mode_t)(*(void***)g_d3d)[8])(g_d3d, 0, mode);
    pp->windowed = TRUE;
    pp->fmt = mode[3];
    pp->refresh = 0;
    pp->interval = 0;
    HWND w = pp->wnd ? pp->wnd : focus;
    if (g_remaster) {
        pp->w = g_rw, pp->h = g_rh;
        pp->count = 1, pp->ms = 0;
        pp->swap = g_vsync ? 4 : 3;   /* D3DSWAPEFFECT_COPY_VSYNC, D3DSWAPEFFECT_COPY */
        if (!g_placed++) window_attach(w);
        return;
    }
    pp->swap = 1;   /* D3DSWAPEFFECT_DISCARD */
    RECT r = { 0, 0, (LONG)pp->w, (LONG)pp->h };
    SetWindowLongA(w, GWL_STYLE, WS_OVERLAPPEDWINDOW | (g_headless ? 0 : WS_VISIBLE));
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(w, HWND_NOTOPMOST, 40, 40, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
}

/* Replaces slot n of a real COM vtable; returns what was there. */
static void* vt_hook(void** vt, int n, void* fn) {
    DWORD old;
    void* was = vt[n];
    VirtualProtect(&vt[n], sizeof vt[n], PAGE_READWRITE, &old);
    vt[n] = fn;
    VirtualProtect(&vt[n], sizeof vt[n], old, &old);
    return was;
}

/* --record out.mp4: the presented frames, from the back buffer, piped to
 * ffmpeg (FFMPEG, else ffmpeg on the PATH): a video frame for each of the
 * game's frames, a drawn one repeated for those the game didn't draw. The
 * video runs at the game's own speed, also when the machine recording it is
 * too slow to keep it (a video in real time made a slow encoder slow the
 * game, which then needed more repeats: it stalled). Loading, which stalls
 * the game's frames, is left out. At the first frame's size: a new size
 * ends it. */
static FILE* g_rec;
static int g_rec_w, g_rec_h, g_rec_done;
static long g_rec_n;
static LONG g_rec_tick0;
static CRITICAL_SECTION g_rec_cs;

static void record_frame(const uint8_t* px, int pitch, int w, int h) {
    EnterCriticalSection(&g_rec_cs);
    if (!g_rec && !g_rec_done) {
        char cmd[MAX_PATH * 2 + 256], ff[MAX_PATH] = "ffmpeg";
        GetEnvironmentVariableA("FFMPEG", ff, sizeof ff);
        _snprintf(cmd, sizeof cmd - 1, "\"\"%s\" -y -loglevel error -f rawvideo -pix_fmt bgr0 -s %dx%d -r %d -i - "
                  "-vf scale=trunc(iw/2)*2:trunc(ih/2)*2 -c:v libx264 -preset veryfast -pix_fmt yuv420p \"%s\"\"",
                  ff, w, h, g_rate, g_record);
        cmd[sizeof cmd - 1] = 0;
        if (!(g_rec = _popen(cmd, "wb"))) { fprintf(stderr, "[record] cannot start %s\n", ff); g_rec_done = 1; }
        else printf("[record] %dx%d at %d a second -> %s\n", w, h, g_rate, g_record);
        g_rec_w = w, g_rec_h = h, g_rec_tick0 = g_ticks, g_rec_n = 0;
    }
    if (g_rec && (w != g_rec_w || h != g_rec_h)) {
        printf("[record] the size changed to %dx%d: the recording ends here\n", w, h);
        _pclose(g_rec), g_rec = NULL, g_rec_done = 1;
    }
    for (long due = g_ticks - g_rec_tick0 + 1; g_rec && g_rec_n < due; g_rec_n++)
        for (int y = 0; y < h; y++) fwrite(px + (size_t)y * pitch, 4, (size_t)w, g_rec);
    LeaveCriticalSection(&g_rec_cs);
}
static void record_finish(void) {
    if (!g_record) return;
    EnterCriticalSection(&g_rec_cs);
    if (g_rec) {
        _pclose(g_rec), g_rec = NULL;
        printf("[record] %ld frames, %.1f s -> %s\n", g_rec_n, (double)g_rec_n / g_rate, g_record);
    }
    g_rec_done = 1;
    LeaveCriticalSection(&g_rec_cs);
}

/* Present: counts frames, takes a due --shot and the --record frame from the
 * back buffer (made lockable in windowed()), and puts a fixed size's picture
 * in the window at its shape. IDirect3DDevice8::GetBackBuffer is slot 16;
 * IDirect3DSurface8 GetDesc 8, LockRect 9, UnlockRect 10. */
typedef HRESULT (WINAPI *present_t)(void*, const RECT*, const RECT*, HWND, const void*);
static present_t g_present_fn;
/* --peek ADDR: a dword of the game's, printed when it changes (each present). */
static uint32_t g_peek[8], g_peek_was[8];
static int g_npeek;
static volatile LONG g_transforms;   /* SetTransform calls seen, for the stats line */

/* --counters S1 S2: the game's data at game second S1 and S2 compared; each
 * dword that went down by about the frames between (a countdown in frames,
 * or in 60ths of a second) is printed, for finding the game's clocks. */
static LONG g_cnt_at[2];
static uint32_t* g_cnt_snap;
static LONG g_cnt_tick;
#define CNT_LO 0x004ED000u
#define CNT_HI 0x00AB0000u
static void counters_check(void) {
    if (!g_cnt_at[1]) return;
    if (!g_cnt_snap && g_ticks >= g_cnt_at[0]) {
        size_t n = (CNT_HI - CNT_LO) / 4;
        if ((g_cnt_snap = malloc(n * 4))) memcpy(g_cnt_snap, (void*)(uintptr_t)CNT_LO, n * 4), g_cnt_tick = g_ticks;
    } else if (g_cnt_snap && g_ticks >= g_cnt_at[1]) {
        LONG dt = g_ticks - g_cnt_tick;
        const uint32_t* now = (const uint32_t*)(uintptr_t)CNT_LO;
        printf("[counters] ticks %ld..%ld (%ld): dwords that went down by %ld..%ld\n", g_cnt_tick, g_ticks, dt,
               dt * 9 / 10, dt * 13 / 10);
        for (size_t i = 0; i < (CNT_HI - CNT_LO) / 4; i++) {
            int32_t was = (int32_t)g_cnt_snap[i], is = (int32_t)now[i], d = was - is;
            if (was > 0 && was < 100000 && d >= dt * 9 / 10 && d <= dt * 13 / 10)
                printf("[counters]   %08X: %d -> %d (%.3f a frame)\n", CNT_LO + (uint32_t)i * 4, was, is, (double)d / dt);
        }
        free(g_cnt_snap), g_cnt_snap = NULL, g_cnt_at[1] = 0;
    }
}

static HRESULT WINAPI hook_Present(void* dev, const RECT* src, const RECT* dst, HWND w, const void* dirty) {
    static DWORD next;
    if (InterlockedIncrement(&g_frames) == 1) g_first_frame_ms = GetTickCount();
    counters_check();
    for (int i = 0; i < g_npeek; i++)
        if (MEM32(g_peek[i]) != g_peek_was[i] || g_frames == 1)
            printf("[peek] frame %ld (tick %ld, %lu ms): [%08X] = %08X\n", g_frames, g_ticks,
                   GetTickCount() - g_first_frame_ms, g_peek[i], g_peek_was[i] = MEM32(g_peek[i]));
    g_menu_last = g_menu_now, g_menu_now = 0;
    if ((int)(GetTickCount() - next) >= 0) {
        if (next) printf("[d3d8] %ld frames drawn, %ld of the game's, %ld transforms\n", g_frames, g_ticks, g_transforms);
        next = GetTickCount() + 5000;
    }
    if (g_shot_due || (g_record && !g_rec_done)) {
        void* bb = NULL;
        typedef HRESULT (WINAPI *getbb_t)(void*, UINT, UINT, void**);
        if (((getbb_t)(*(void***)dev)[16])(dev, 0, 0, &bb) == 0 && bb) {
            void** svt = *(void***)bb;
            UINT desc[8];   /* D3DSURFACE_DESC: format, type, usage, pool, size, ms, w, h */
            struct { INT pitch; void* bits; } lr;
            ((HRESULT (WINAPI*)(void*, UINT*))svt[8])(bb, desc);
            if (((HRESULT (WINAPI*)(void*, void*, const RECT*, DWORD))svt[9])(bb, &lr, NULL, 0x10 /* READONLY */) == 0) {
                if (g_shot_due) {
                    write_bmp(g_shot_file[g_shot_next], lr.bits, lr.pitch, desc[6], desc[7]);
                    printf("[shot] tick %ld, frame %ld (%lu ms), %ux%u fmt %u -> %s\n", g_ticks, g_frames, GetTickCount() - g_first_frame_ms,
                           desc[6], desc[7], desc[0], g_shot_file[g_shot_next]);
                }
                if (g_record && !g_rec_done) record_frame(lr.bits, lr.pitch, desc[6], desc[7]);
                ((HRESULT (WINAPI*)(void*))svt[10])(bb);
            } else {
                printf("[shot] back buffer not lockable\n");
            }
            ((ULONG (WINAPI*)(void*))svt[2])(bb);
        }
        if (g_shot_due) g_shot_next++, InterlockedExchange(&g_shot_due, 0);
    }
    RECT c, d;
    if (g_remaster && !g_fullscreen && !dst && g_game_wnd && GetClientRect(g_game_wnd, &c) &&
        c.right > 0 && c.bottom > 0 && (c.right != g_rw || c.bottom != g_rh)) {
        /* a fixed size, or the window mid-drag: scaled to fit, centered */
        double k = fmin((double)c.right / g_rw, (double)c.bottom / g_rh);
        int dw = (int)(g_rw * k + 0.5), dh = (int)(g_rh * k + 0.5);
        SetRect(&d, (c.right - dw) / 2, (c.bottom - dh) / 2, (c.right - dw) / 2 + dw, (c.bottom - dh) / 2 + dh);
        dst = &d;
    }
    return g_present_fn(dev, src, dst, w, dirty);
}

/* A new window size asks the game for a device reset, which it does at once
 * (its frame starts with this test), at the new size (hook_Reset). */
static HRESULT WINAPI hook_SetTransform(void* dev, UINT state, const float* m);
static HRESULT WINAPI hook_TestCooperativeLevel(void* dev) {
    HRESULT hr = g_test_coop(dev);
    InterlockedIncrement(&g_ticks);   /* the game's frame (sub_0040B0C0) starts with this test */
    /* The device's vtable is its own (on the heap), and the runtime puts its
     * state setters back in it at EndStateBlock (the game's text, the DX8
     * SDK's CD3DFont, records state blocks on every reset): SetTransform is
     * hooked again before each frame. */
    void** vt = *(void***)dev;
    if (vt[37] != (void*)hook_SetTransform) g_set_transform = (set_transform_t)vt_hook(vt, 37, hook_SetTransform);
    return hr == 0 && g_pending_w ? (HRESULT)0x88760869 /* D3DERR_DEVICENOTRESET */ : hr;
}

/* Hor+: a perspective projection (_34 -1 or 1, _44 0: the game's is
 * D3DXMatrixPerspectiveFovRH's, sub_004869E7) at the real shape. Its
 * vertical view (_22) is the game's; wider than 4:3, the horizontal view
 * (_11) is as wide as the screen, so more is seen beside it; narrower, the
 * horizontal view is the game's at 4:3 and more is seen above and below. */
static HRESULT WINAPI hook_SetTransform(void* dev, UINT state, const float* m) {
    static int said;
    InterlockedIncrement(&g_transforms);
    if (state == 3 && m && said < 4) {
        said++;
        printf("[d3d8] projection: _11 %.4f _22 %.4f (shape %.4f) _31 %.4f _32 %.4f _34 %.1f _44 %.1f\n",
               m[0], m[5], m[0] ? m[5] / m[0] : 0, m[8], m[9], m[11], m[15]);
    }
    if (g_remaster && state == 3 && m && fabsf(m[11]) == 1.0f && m[15] == 0.0f && m[0] && m[5]) {
        float p[16], a = (float)g_rw / g_rh;
        memcpy(p, m, sizeof p);
        if (a >= 4.0f / 3) p[0] = m[5] / a;
        else p[0] = m[5] * 0.75f, p[5] = p[0] * a;
        p[8] *= p[0] / m[0], p[9] *= p[5] / m[5];   /* an off-center view keeps its place */
        return g_set_transform(dev, state, p);
    }
    return g_set_transform(dev, state, m);
}

static HWND g_focus;
static HRESULT WINAPI hook_Reset(void* dev, pp8_t* pp) {
    if (g_pending_w) {   /* the window's new size */
        g_rw = InterlockedExchange(&g_pending_w, 0), g_rh = InterlockedExchange(&g_pending_h, 0);
        apply_size();
    }
    printf("[d3d8] Reset %ux%u fmt %u %s\n", pp->w, pp->h, pp->fmt, pp->windowed ? "windowed" : "fullscreen");
    windowed(pp, g_focus);
    HRESULT hr = g_reset(dev, pp);
    printf("[d3d8] Reset %ux%u -> %08lX\n", pp->w, pp->h, hr);
    return hr;
}

static HRESULT WINAPI hook_CreateDevice(void* d3d, UINT adapter, UINT type, HWND focus, DWORD flags,
                                        pp8_t* pp, void** out) {
    printf("[d3d8] CreateDevice %ux%u fmt %u %s, swap %u, refresh %u, interval %08X, flags %08X\n",
           pp->w, pp->h, pp->fmt, pp->windowed ? "windowed" : "fullscreen", pp->swap,
           pp->refresh, pp->interval, flags);
    g_d3d = d3d, g_focus = focus;
    {   /* which adapter: on a VM the default can be the virtual display's (WARP), not the GPU.
         * IDirect3D8::GetAdapterIdentifier is slot 5; D3DADAPTER_IDENTIFIER8: Driver[512],
         * Description[512], DriverVersion, VendorId, DeviceId, ... */
        struct { char driver[512], desc[512]; LARGE_INTEGER ver; DWORD vendor, device, subsys, rev; GUID id; DWORD whql; } ai;
        typedef HRESULT (WINAPI *ident_t)(void*, UINT, DWORD, void*);
        UINT n = ((UINT (WINAPI*)(void*))(*(void***)d3d)[4])(d3d);   /* GetAdapterCount, slot 4 */
        for (UINT i = 0; i < n; i++)
            if (((ident_t)(*(void***)d3d)[5])(d3d, i, 2 /* D3DENUM_NO_WHQL_LEVEL */, &ai) == 0)
                printf("[d3d8] adapter %u of %u%s: %s (vendor %04lX, device %04lX, %s)\n", i, n,
                       i == adapter ? ", the game's" : "", ai.desc, ai.vendor, ai.device, ai.driver);
    }
    windowed(pp, focus);
    HRESULT hr = g_create_dev(d3d, adapter, type, focus, flags, pp, out);
    printf("[d3d8] CreateDevice %ux%u -> %08lX\n", pp->w, pp->h, hr);
    if (hr == 0 && *out) {
        void** vt = **(void****)out;
        g_dev = *out;
        if (g_remaster && g_game_wnd) window_size_changed(g_game_wnd, 0);   /* the work area may have made it smaller */
        if (vt[14] != (void*)hook_Reset) {
            g_reset = (reset_t)vt_hook(vt, 14, hook_Reset);
            g_present_fn = (present_t)vt_hook(vt, 15, hook_Present);
            g_test_coop = (test_coop_t)vt_hook(vt, 3, hook_TestCooperativeLevel);
            g_set_transform = (set_transform_t)vt_hook(vt, 37, hook_SetTransform);
        }
    }
    return hr;
}

static void shim_Direct3DCreate8(void) {
    typedef void* (WINAPI *create_t)(UINT);
    static create_t create;
    if (!create) create = (create_t)GetProcAddress(LoadLibraryA("d3d8.dll"), "Direct3DCreate8");
    void* d3d = create(ARG(0));
    if (d3d) {
        void** vt = *(void***)d3d;
        if (vt[15] != (void*)hook_CreateDevice) g_create_dev = (create_dev_t)vt_hook(vt, 15, hook_CreateDevice);
    }
    g_eax = (uint32_t)(uintptr_t)d3d;
    g_esp += 4 + 1 * 4;
}

/* Once the remaster has the window (window_attach), its style and its place
 * are the presenter's. The game's framework (the SDK's CD3DApplication)
 * would undo them: after making the device it puts the window back at its
 * own 512x384 bounds, and going fullscreen (as it does at the start) it
 * makes the window a popup, which F11 could then not bring back. */
static int game_window_kept(HWND w, const char* what) {
    static int once;
    if (!g_remaster || !g_placed || w != g_game_wnd) return 0;
    if (!once++) printf("[host] %s from sub_%08X: the window is the presenter's, ignored\n", what, g_cur_func);
    return 1;
}
static void shim_SetWindowLongA(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    int i = (int)ARG(1);
    LONG v = (LONG)ARG(2), r;
    if (i == GWL_STYLE && g_headless) v &= ~WS_VISIBLE;
    if ((i == GWL_STYLE || i == GWL_EXSTYLE) && game_window_kept(w, "SetWindowLongA"))
        UNLOCKED(r = GetWindowLongA(w, i));
    else
        UNLOCKED(r = SetWindowLongA(w, i, v));
    g_eax = (uint32_t)r;
    g_esp += 4 + 3 * 4;
}
static void shim_SetWindowPos(void) {
    uint32_t a[7];
    for (int i = 0; i < 7; i++) a[i] = ARG(i);
    BOOL r = TRUE;
    if (g_headless) a[6] &= ~SWP_SHOWWINDOW;
    if (!game_window_kept((HWND)(uintptr_t)a[0], "SetWindowPos"))
        UNLOCKED(r = SetWindowPos((HWND)(uintptr_t)a[0], (HWND)(uintptr_t)a[1], (int)a[2], (int)a[3],
                                  (int)a[4], (int)a[5], a[6]));
    g_eax = r;
    g_esp += 4 + 7 * 4;
}

/* CloseWindow minimizes. The game does it to its window whenever another
 * window is in front (sub_0040A730); windowed, it never does. */
static void shim_CloseWindow(void) {
    static int once;
    if (!once++) printf("[host] CloseWindow from sub_%08X%s\n", g_cur_func, g_fullscreen ? "" : ": ignored");
    if (g_fullscreen) UNLOCKED(CloseWindow((HWND)(uintptr_t)ARG(0)));
    g_eax = TRUE;
    g_esp += 4 + 1 * 4;
}

static native32_shim_t g_shims[] = {
    { "CloseWindow", shim_CloseWindow },
    { "GetForegroundWindow", shim_GetForegroundWindow },
    { "Direct3DCreate8", shim_Direct3DCreate8 },
    { "ShowWindow", shim_ShowWindow },
    { "CreateWindowExA", shim_CreateWindowExA },
    { "SetWindowLongA", shim_SetWindowLongA },
    { "SetWindowPos", shim_SetWindowPos },
    { "DirectInput8Create", shim_DirectInput8Create },
    { "RaiseException", shim_RaiseException },
    { "CreateFileA", shim_CreateFileA },
    { "MessageBoxA", shim_MessageBoxA },
    { "OutputDebugStringA", shim_OutputDebugStringA },
    { "ExitProcess", shim_ExitProcess },
    { "GetModuleHandleA", shim_GetModuleHandleA },
    { "GetModuleFileNameA", shim_GetModuleFileNameA },
    { "GetCommandLineA", shim_GetCommandLineA },
};

/* ---- muted by default -------------------------------------------------------
 * Every run is silent until sound is being tested (--sound). */
static const GUID kCLSID_MMDeviceEnumerator =
    { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID kIID_IMMDeviceEnumerator =
    { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID kIID_IAudioSessionManager =
    { 0xBFA971F1, 0x4D5E, 0x40BB, { 0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE4 } };

/* The process's audio session muted, or not. 1: done; 2: there is no audio
 * device; 0: failed. */
static int mute_process(int on) {
    IMMDeviceEnumerator* en = NULL;
    IMMDevice* dev = NULL;
    IAudioSessionManager* mgr = NULL;
    ISimpleAudioVolume* vol = NULL;
    HRESULT hr = CoCreateInstance(&kCLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                  &kIID_IMMDeviceEnumerator, (void**)&en);
    if (SUCCEEDED(hr)) hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) { IMMDeviceEnumerator_Release(en); return 2; }
    if (SUCCEEDED(hr)) hr = IMMDevice_Activate(dev, &kIID_IAudioSessionManager, CLSCTX_ALL, NULL, (void**)&mgr);
    if (SUCCEEDED(hr)) hr = IAudioSessionManager_GetSimpleAudioVolume(mgr, &GUID_NULL, FALSE, &vol);
    if (SUCCEEDED(hr)) hr = ISimpleAudioVolume_SetMute(vol, on, NULL);
    if (vol) ISimpleAudioVolume_Release(vol);
    if (mgr) IAudioSessionManager_Release(mgr);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    return SUCCEEDED(hr);
}

/* ---- reports ---------------------------------------------------------------- */
recomp_func_t recomp_lookup_manual(uint32_t va) {
    (void)va;
    return NULL;
}

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);
}

/* Added after native32's own handler, so callbacks are resolved first and only
 * real faults get here. */
static char g_crash_buf[4096];
static int g_crash_len;
static void crash_emit(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(g_crash_buf + g_crash_len, sizeof g_crash_buf - 1 - g_crash_len, fmt, ap);
    va_end(ap);
    if (n > 0) g_crash_len += n;
}

static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&once, 1)) TerminateProcess(GetCurrentProcess(), 3);
    crash_emit("\n=== fault 0x%08lX at 0x%p, thread %lu ===\n", r->ExceptionCode,
               r->ExceptionAddress, GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        ULONG_PTR op = r->ExceptionInformation[0];
        uint32_t at = (uint32_t)r->ExceptionInformation[1];
        crash_emit("  %s of 0x%08X%s\n", op == 0 ? "read" : op == 1 ? "write" : "execute", at,
                   native32_in_guest(at) ? " (inside the guest image)" : at < 0x10000 ? " (null/low)" : "");
    }
    crash_emit("  in lifted sub_%08X, last native call %s\n", g_cur_func, g_cur_import);
    crash_emit("  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
               g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    crash_emit("last indirect calls (newest first):\n");
    for (int i = 1; i <= 12 && i <= (int)g_icall_trace_idx; i++) {
        uint32_t k = (g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1);
        const char* nm = native32_name(g_icall_trace[k]);
        crash_emit("  0x%08X  from 0x%08X  %s\n", g_icall_trace[k], g_icall_from[k], nm ? nm : "");
    }
    DWORD w;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), g_crash_buf, (DWORD)g_crash_len, &w, NULL);
    recomp_trace_flush();
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* --sample: the lifted function running, ten times a second, for a while. */
static int g_sample;
static DWORD WINAPI sampler(LPVOID unused) {
    (void)unused;
    for (int i = 0; i < 400; i++) {
        Sleep(100);
        printf("[sample] %5.1fs sub_%08X %s\n", i / 10.0, g_cur_func, g_cur_import ? g_cur_import : "");
    }
    return 0;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X, last native call %s, %u indirect calls\n",
            g_watchdog_s, g_cur_func, g_cur_import, g_icall_count);
    native32_dump_icalls(8);
    recomp_trace_flush();
    record_finish();
    fflush(stdout);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

/* ---- settings: the presenter's ini, crazytaxirecomp.ini beside the program ----
 * [crazytaxi]: resolution and pad are the title's; fullscreen, vsync and the
 * window's last place (window=x,y,w,h) the presenter's (present_load_settings,
 * F10, F11). Written with the defaults on the first run; the command line
 * wins. --classic is the original: 640x480, 4:3, none of the remaster's
 * display. */
#define SECTION "crazytaxi"
static const char k_ini_defaults[] =
    "; Crazy Taxi recomp settings (F10 in the game changes them). The command line wins.\r\n"
    "[crazytaxi]\r\n"
    "; the size the game draws at: window (the window's own, as it is resized),\r\n"
    "; screen (the monitor's), or WxH (1920x1080, scaled into the window)\r\n"
    "resolution=window\r\n"
    "; 1: borderless fullscreen (F11 and Alt+Enter switch)\r\n"
    "fullscreen=0\r\n"
    "; 1: each frame waits for the display (the game keeps its own pace either way)\r\n"
    "vsync=0\r\n"
    "; the game's frames a second: 60, the arcade's (its clocks count 60ths), or 50,\r\n"
    "; the PC original's, where its countdown took 1.2 s a second\r\n"
    "rate=60\r\n"
    "; 0: no Xbox pad\r\n"
    "pad=1\r\n";

static char g_res_name[32] = "window";   /* the resolution setting: window, screen or WxH */
static const char* const k_sizes[] = { "1280x720", "1600x900", "1920x1080", "2560x1080", "2560x1440",
                                       "3440x1440", "3840x2160" };
#define NSIZES (int)(sizeof k_sizes / sizeof k_sizes[0])

static int parse_wxh(const char* s, int* w, int* h) {
    int a = 0, b = 0;
    if (sscanf(s, "%dx%d", &a, &b) != 2 || a < 320 || b < 240 || a > 7680 || b > 4320) return 0;
    *w = a, *h = b;
    return 1;
}

/* The monitor's size: the game window's, or the primary's before there is one. */
static void screen_size(int* w, int* h) {
    MONITORINFO mi = { sizeof mi };
    if (g_game_wnd && GetMonitorInfoA(MonitorFromWindow(g_game_wnd, MONITOR_DEFAULTTONEAREST), &mi))
        *w = mi.rcMonitor.right - mi.rcMonitor.left, *h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    else *w = GetSystemMetrics(SM_CXSCREEN), *h = GetSystemMetrics(SM_CYSCREEN);
}

/* A resolution setting: the size it means now (0 x 0 for the window's), and
 * whether that is fixed. 0 if it is none. */
static int res_size(const char* res, int* w, int* h) {
    *w = *h = 0;
    if (!_stricmp(res, "window")) return 1;
    if (!_stricmp(res, "screen")) { screen_size(w, h); return 1; }
    return parse_wxh(res, w, h);
}

/* The F10 menu's items: the resolution, vsync, the pad. A change of size or
 * vsync resets the device (hook_TestCooperativeLevel), as a resize does. */
enum { ID_RES_WINDOW = 1, ID_RES_SCREEN, ID_RES_SIZE, ID_VSYNC = ID_RES_SIZE + 32, ID_PAD };

static void request_reset(int w, int h) {
    InterlockedExchange(&g_pending_h, h);
    InterlockedExchange(&g_pending_w, w);
}

static void ct_menu(void* menu) {
    HMENU m = (HMENU)menu, r = CreatePopupMenu();
    AppendMenuA(r, MF_STRING | (!_stricmp(g_res_name, "window") ? MF_CHECKED : 0), ID_RES_WINDOW, "The window's size");
    AppendMenuA(r, MF_STRING | (!_stricmp(g_res_name, "screen") ? MF_CHECKED : 0), ID_RES_SCREEN, "The screen's");
    for (int i = 0; i < NSIZES; i++)
        AppendMenuA(r, MF_STRING | (!_stricmp(g_res_name, k_sizes[i]) ? MF_CHECKED : 0), ID_RES_SIZE + i, k_sizes[i]);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)r, "Resolution");
    AppendMenuA(m, MF_STRING | (g_vsync ? MF_CHECKED : 0), ID_VSYNC, "Vsync");
    AppendMenuA(m, MF_STRING | (ct_pad_on ? MF_CHECKED : 0), ID_PAD, "Xbox pad");
}

static void ct_command(int id) {
    if (id == ID_VSYNC) {
        g_present.vsync = g_vsync ^= 1;
        present_ini_set_int(SECTION, "vsync", g_vsync);
        request_reset(g_rw, g_rh);
    } else if (id == ID_PAD) {
        ct_pad_on ^= 1;
        present_ini_set_int(SECTION, "pad", ct_pad_on);
    } else if (id >= ID_RES_WINDOW && id < ID_RES_SIZE + NSIZES) {
        const char* name = id == ID_RES_WINDOW ? "window" : id == ID_RES_SCREEN ? "screen" : k_sizes[id - ID_RES_SIZE];
        int w, h;
        RECT c;
        snprintf(g_res_name, sizeof g_res_name, "%s", name);
        present_ini_set(SECTION, "resolution", name);
        res_size(name, &w, &h);
        g_res_fixed = w > 0;
        if (!g_res_fixed && g_game_wnd && GetClientRect(g_game_wnd, &c)) w = c.right, h = c.bottom;
        if (w >= 64 && h >= 64) request_reset(w, h);
        printf("[remaster] resolution: %s (%dx%d)\n", name, w, h);
    }
}

static void ct_mute(int on) { mute_process(on); }

present_hooks present_title = {
    .name = "Crazy Taxi", .section = SECTION, .shape_w = 16, .shape_h = 9,
    .menu = ct_menu, .command = ct_command, .mute = ct_mute,
};

/* The ini, with the defaults the first time (vsync off, for the game's own
 * pacing), then the presenter's settings in it. */
static void settings_first(void) {
    const char* ini = present_ini();
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = fopen(ini, "wb");
        if (f) fwrite(k_ini_defaults, 1, sizeof k_ini_defaults - 1, f), fclose(f);
    }
    present_load_settings();
}

/* After the command line: res (window, screen or WxH) and win (the window's
 * first client size) from it or the ini. */
static void settings_load(const char* res, const char* win, int pad) {
    char v[64];
    RECT work;
    if (!res) present_ini_get(SECTION, "resolution", "window", v, sizeof v), res = v;
    ct_pad_on = pad >= 0 ? pad : present_ini_int(SECTION, "pad", 1) != 0;
    if (!g_rate) g_rate = present_ini_int(SECTION, "rate", 60) == 50 ? 50 : 60;
    g_vsync = g_present.vsync;
    if (!g_remaster) { g_rw = 640, g_rh = 480; return; }

    /* The window: as asked, else 1280x720; at most 85% of the work area, at its shape. */
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
    int aw = (work.right - work.left) * 85 / 100, ah = (work.bottom - work.top) * 85 / 100, fw, fh;
    if (!win || !parse_wxh(win, &g_win_w, &g_win_h)) g_win_w = 1280, g_win_h = 720;
    if (!res_size(res, &fw, &fh)) {
        fprintf(stderr, "resolution \"%s\": window, screen or WxH (320x240 to 7680x4320)\n", res);
        res = "window", fw = fh = 0;
    }
    snprintf(g_res_name, sizeof g_res_name, "%s", res);
    if (fw) {
        g_res_fixed = 1, g_rw = fw, g_rh = fh;
        if (!win) g_win_w = fw, g_win_h = fh;
    }
    if (g_win_w > aw || g_win_h > ah) {   /* too big for the screen: its shape, smaller */
        double k = fmin((double)aw / g_win_w, (double)ah / g_win_h);
        g_win_w = (int)(g_win_w * k), g_win_h = (int)(g_win_h * k);
    }
    if (!g_res_fixed) g_rw = g_win_w, g_rh = g_win_h;   /* until the window has its place (window_attach) */
    printf("  display: %s, %s%s\n", g_res_name, g_present.fullscreen ? "borderless fullscreen" : "a window",
           g_vsync ? ", vsync" : "");
}

/* MSVC's longjmp (run_lift.py PATCHES), from HotD2. jmp_buf: ebp, ebx, edi,
 * esi, esp at the setjmp call (on its return address), return address. The
 * lifted frame that owns that stack resumes at the landing pad after its
 * setjmp call, with setjmp "returning" val. A lifted call pushes no real
 * return address (RECOMP_RETADDR=0), so the pad is found by the owner. */
extern const uint32_t ct_setjmp_resume[][2];   /* recomp_dispatch.c */
void ct_longjmp(uint32_t jb, uint32_t val) {
    uint32_t esp = MEM32(jb + 0x10) + 4;          /* the return address popped */
    recomp_ehframe_t* f = recomp_eh_owner(esp);
    uint32_t resume = 0;
    int pads = 0;
    for (int i = 0; f && ct_setjmp_resume[i][0]; i++)
        if (ct_setjmp_resume[i][0] == f->func) resume = ct_setjmp_resume[i][1], pads++;
    if (!resume || pads > 1) {
        fprintf(stderr, "[longjmp] buffer 0x%08X (esp 0x%08X): %s\n", jb, esp,
                resume ? "its owner calls setjmp more than once" : "no lifted setjmp caller owns it");
        TerminateProcess(GetCurrentProcess(), 3);
    }
    printf("[longjmp] to sub_%08X at 0x%08X\n", f->func, resume);
    g_ebp = MEM32(jb), g_ebx = MEM32(jb + 4), g_edi = MEM32(jb + 8), g_esi = MEM32(jb + 0xC);
    g_esp = esp;
    g_eax = val ? val : 1;
    recomp_eh_resume(f, resume);
}

int main(int argc, char** argv) {
    const char* exe = "work\\CRAZY_TAXI_PC.EXE";
    const char* game = "game";
    char exe_full[MAX_PATH], game_full[MAX_PATH], guest_args[512] = "";
    const char *res = NULL, *win = NULL;
    int run = 0, sound = 0, pad = -1, rate = 0;
    setvbuf(stdout, NULL, _IONBF, 0);   /* a fault ends the run with TerminateProcess */
    InitializeCriticalSection(&g_rec_cs);
    settings_first();   /* the ini; the command line wins */
    for (int i = 1; i < argc; i++) {
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--sound")) sound = 1;
        else if (!strcmp(argv[i], "--headless")) g_headless = 1;
        else if (!strcmp(argv[i], "--exclusive")) g_fullscreen = 1, g_remaster = 0;
        else if (!strcmp(argv[i], "--classic")) g_remaster = 0;
        else if (!strcmp(argv[i], "--res") && i + 1 < argc) res = argv[++i];
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) rate = atoi(argv[++i]) == 50 ? 50 : 60;
        else if (!strcmp(argv[i], "--window") && i + 1 < argc) win = argv[++i];
        else if (!strcmp(argv[i], "--no-pad")) pad = 0;
        else if (!strcmp(argv[i], "--pad") && i + 6 < argc) {   /* S BUTTONS LX RT LT MS: a scripted pad */
            double at = atof(argv[i + 1]), lx = atof(argv[i + 3]), rt = atof(argv[i + 4]), lt = atof(argv[i + 5]);
            ct_pad_script(at, strtoul(argv[i + 2], NULL, 0), lx, rt, lt, strtoul(argv[i + 6], NULL, 0));
            i += 6;
        }
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) {
            static char rec[MAX_PATH];   /* the game runs in its own folder */
            GetFullPathNameA(argv[++i], MAX_PATH, rec, NULL);
            g_record = rec;
        }
        else if (!strcmp(argv[i], "--sample")) g_sample = 1;
        else if (!strcmp(argv[i], "--peek") && i + 1 < argc && g_npeek < 8) g_peek[g_npeek++] = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--sprites") && i + 2 < argc) {
            g_spr_from = (LONG)(atof(argv[i + 1]) * 50), g_spr_to = g_spr_from + atoi(argv[i + 2]);
            i += 2;
        }
        else if (!strcmp(argv[i], "--counters") && i + 2 < argc) {
            g_cnt_at[0] = (LONG)(atof(argv[i + 1]) * 50), g_cnt_at[1] = (LONG)(atof(argv[i + 2]) * 50);
            i += 2;
        }
        else if (!strcmp(argv[i], "--post") && i + 2 < argc && g_nposts < 16) {
            g_posts[g_nposts].at = (DWORD)(atof(argv[i + 1]) * 1000);
            g_posts[g_nposts++].vk = (int)strtoul(argv[i + 2], NULL, 0);
            i += 2;
        }
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 8) {
            g_shot_s[g_shots] = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--key") && i + 3 < argc && g_nkeys < 1024) {
            g_keys[g_nkeys].at = (DWORD)(atof(argv[++i]) * 1000);
            g_keys[g_nkeys].dik = (int)strtoul(argv[++i], NULL, 0) & 0xFF;
            g_keys[g_nkeys++].ms = strtoul(argv[++i], NULL, 0);
        }
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe = argv[++i];
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--args") && i + 1 < argc) _snprintf(guest_args, sizeof guest_args - 1, " %s", argv[++i]);
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (present_arg(argc, argv, &i)) ;   /* --fullscreen, --windowed, --vsync 0|1 */
        else {
            printf("usage: crazytaxirecomp --run [--res window|screen|WxH] [--window WxH] [--fullscreen|--windowed]\n"
                   "             [--vsync 0|1] [--rate 50|60] [--no-pad] [--classic] [--exclusive] [--sound]\n"
                   "             [--headless] [--record out.mp4] [--shot S file.bmp] [--key S DIK MS]\n"
                   "             [--pad S BUTTONS LX RT LT MS] [--post S VK] [--watchdog S] [--sample]\n"
                   "             [--peek ADDR] [--sprites S N] [--counters S1 S2]\n"
                   "             [--exe work\\CRAZY_TAXI_PC.EXE] [--game game] [--args \"<game switches>\"]\n"
                   "             [--callbacks] [--native-trace]\n"
                   "  settings: crazytaxirecomp.ini beside the program (made on the first run)\n");
            recomp_trace_help();
            return argv[i][1] == 'h' || argv[i][2] == 'h' ? 0 : 1;
        }
    }
    if (g_remaster) present_dpi_aware();   /* the window's real pixels: the game draws at them */
    g_rate = g_remaster ? rate : 50;       /* 0: the ini's */
    settings_load(res, win, pad);
    GetFullPathNameA(exe, MAX_PATH, exe_full, NULL);
    GetFullPathNameA(game, MAX_PATH, game_full, NULL);
    cd_pick(game_full);
    _snprintf(g_guest_exe, sizeof g_guest_exe - 1, "%s\\CRAZY_TAXI_PC.EXE", game_full);
    _snprintf(g_guest_cmdline, sizeof g_guest_cmdline - 1, "\"%s\"%s", g_guest_exe, guest_args);

    native32_init();
    AddVectoredExceptionHandler(0, crash);
    printf("Crazy Taxi recomp host\n  lifted functions in dispatch: %u\n", recomp_dispatch_count);

    uint32_t span = native32_map(exe_full, IMAGE_BASE);
    if (!span) { fprintf(stderr, "cannot map %s at 0x%08X\n", exe_full, IMAGE_BASE); return 1; }
    printf("  mapped %s: 0x%08X-0x%08X\n", exe, IMAGE_BASE, IMAGE_BASE + span);
    if (g_rate != 50) {   /* the frame budget (a double in .rdata), for 60 a second */
        DWORD old;
        VirtualProtect((void*)(uintptr_t)0x004C1308u, 8, PAGE_READWRITE, &old);
        *(double*)(uintptr_t)0x004C1308u = 1.0 / g_rate;
        VirtualProtect((void*)(uintptr_t)0x004C1308u, 8, old, &old);
    }
    printf("  the game at %d frames a second%s\n", g_rate, g_rate == 50 ? " (the PC original's)" : "");
    if (native32_bind(IMAGE_BASE, g_shims, (int)(sizeof g_shims / sizeof g_shims[0]))) return 1;
    printf("  guest command line %s\n", g_guest_cmdline);
    if (!run) {
        printf("\n(dry run: image mapped and bound; --run enters 0x%08X)\n", ct_entry_va);
        return 0;
    }
    /* The game opens its data relative to its working directory. */
    if (!SetCurrentDirectoryA(game_full)) { fprintf(stderr, "cannot enter %s\n", game_full); return 1; }
    CoInitialize(NULL);
    /* Muted unless --sound (a test run), or when the ini's [sound] mute (the
     * F10 menu's Mute) or PCRECOMP_MUTE=1 says so. */
    if (g_present.muted) sound = 0;
    g_present.muted = !sound;
    int m = sound ? 1 : mute_process(1);
    if (!m) {
        fprintf(stderr, "cannot mute the process audio session; pass --sound to run with sound\n");
        return 1;
    }
    printf("  audio: %s\n", sound ? "on (--sound)" : m == 2 ? "muted (no audio device)" : "muted (--sound to hear it)");
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_sample) CloseHandle(CreateThread(NULL, 0, sampler, NULL, 0, NULL));
    if (g_shots) CloseHandle(CreateThread(NULL, 0, shot_thread, NULL, 0, NULL));
    if (g_nkeys || g_nposts) CloseHandle(CreateThread(NULL, 0, key_thread, NULL, 0, NULL));
    printf("  entering 0x%08X\n\n", ct_entry_va);
    native32_call_guest(ct_entry_va, 0, NULL);
    printf("\nentry returned eax=%08X\n", g_eax);
    return (int)g_eax;
}

