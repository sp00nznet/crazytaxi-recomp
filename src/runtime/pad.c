/*
 * pad.c - an Xbox pad for Crazy Taxi: pcrecomp's present_pad_read (XInput,
 * the first controller connected, only while the game's window is in front),
 * mapped onto the game's own controls.
 *
 * The game has its own pad, a Dreamcast one (PDS_PERIPHERAL at *0x65256C,
 * filled from the keyboard and a DirectInput joystick by sub_00421CB0), and
 * its own key table (0x6524F0, TAXI.CFG's). The Xbox pad goes in both ways:
 *   - its buttons press the game's keys (ct_pad_keys, ORed into the
 *     keyboard's DirectInput state), so menus, Start, the gears and the
 *     destination reminder behave exactly as the keys do;
 *   - its stick and triggers are analog (ct_pad_merge, run after the game's
 *     own pad read, run_lift.py PATCHES): steering in x1, the throttle in R
 *     and the brake in L, as a Dreamcast pad's.
 *
 *   left stick   steer          RT / LT       accelerate / brake
 *   RB or B      Drive          LB or A       Reverse (A also decides in menus)
 *   Y            destination    Start         start, pause
 *   d-pad        the arrows (menus; up/down also accelerate/brake, as the keys do)
 *
 * The presenter's controller.ini mapper posts window messages; the game
 * reads its keyboard through DirectInput, so it would see none of them.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native32.h"
#include "present/present.h"
#include "pad.h"

int ct_pad_on = 1;            /* [crazytaxi] pad, --no-pad, the F10 menu */

/* --pad S BUTTONS LX RT LT MS (host.c): the pad's state, scripted on the
 * game's frame clock, in place of a controller (netlab has none). Buttons in
 * XInput's bits. */
static struct { DWORD at, ms; unsigned buttons; float lx, rt, lt; } g_script[256];
static int g_nscript;
extern volatile LONG g_ticks;   /* host.c: the game's frames, 50 a second */

void ct_pad_script(double at_s, unsigned buttons, double lx, double rt, double lt, DWORD ms) {
    if (g_nscript >= 256) return;
    g_script[g_nscript].at = (DWORD)(at_s * 1000);
    g_script[g_nscript].ms = ms;
    g_script[g_nscript].buttons = buttons;
    g_script[g_nscript].lx = (float)lx, g_script[g_nscript].rt = (float)rt, g_script[g_nscript].lt = (float)lt;
    g_nscript++;
}

static int pad_read(present_pad* p) {
    memset(p, 0, sizeof *p);
    if (!ct_pad_on) return 0;
    if (!g_nscript) return present_pad_read(p);
    DWORD now = (DWORD)g_ticks * 20;   /* scripted: the latest step that covers now */
    int hit = 0;
    for (int i = 0; i < g_nscript; i++)
        if (now >= g_script[i].at && now < g_script[i].at + g_script[i].ms) {
            p->buttons = g_script[i].buttons, p->lx = g_script[i].lx;
            p->rt = g_script[i].rt, p->lt = g_script[i].lt, hit = 1;
        }
    return hit;
}

/* One read per game poll: the keys (from inside the poll's GetDeviceState)
 * and the merge (at its end) see the same state. */
static present_pad g_now;
static int g_have;

/* The game's key table (TAXI.CFG, or the defaults sub_00408DA0 writes):
 * menu up, menu down, left, right, start, accelerate, brake, drive, reverse,
 * destination reminder; DIK_ codes. */
#define KEY(i) MEM32(0x006524F0u + 4 * (i))
enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_START, K_ACCEL, K_BRAKE, K_DRIVE, K_REVERSE, K_DEST };

void ct_pad_keys(uint8_t* keys, DWORD n) {
    static const struct { unsigned bit; int key; } map[] = {
        { PRESENT_PAD_UP, K_UP }, { PRESENT_PAD_DOWN, K_DOWN }, { PRESENT_PAD_LEFT, K_LEFT },
        { PRESENT_PAD_RIGHT, K_RIGHT }, { PRESENT_PAD_START, K_START }, { PRESENT_PAD_RB, K_DRIVE },
        { PRESENT_PAD_B, K_DRIVE }, { PRESENT_PAD_LB, K_REVERSE }, { PRESENT_PAD_A, K_REVERSE },
        { PRESENT_PAD_Y, K_DEST },
    };
    static unsigned said = ~0u;
    g_have = pad_read(&g_now);
    if (g_have && g_now.buttons != said) printf("[pad] buttons %04X\n", said = g_now.buttons);
    if (!g_have) return;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        uint32_t dik = KEY(map[i].key);
        if ((g_now.buttons & map[i].bit) && dik < n) keys[dik] |= 0x80;
    }
}

/* Past the deadzone, rescaled to 0..1 beyond it. */
static float axis(float v, float dead) {
    float m = fabsf(v);
    if (m < dead) return 0;
    return (v > 0 ? 1 : -1) * fminf(1.0f, (m - dead) / (1 - dead));
}

/* PDS_PERIPHERAL: on +8, press +0x10, r +0x18, l +0x1A, x1 +0x1C (-128..127).
 * The keyboard's accelerate and brake set the digital R and L bits
 * (0x10000, 0x20000) on and pressed while held, and R or L at 255; a
 * trigger does the same past an eighth of its travel, at its own depth. */
void ct_pad_merge(void) {
    uint32_t pd = MEM32(0x0065256Cu);
    if (!g_have || !pd) return;
    float x = axis(g_now.lx, 0.24f);
    int r = (int)(g_now.rt * 255 + 0.5f), l = (int)(g_now.lt * 255 + 0.5f);
    if (x != 0) *(int16_t*)(uintptr_t)(pd + 0x1C) = (int16_t)lrintf(x * 127);
    if (r > 32) {
        if (r > *(uint16_t*)(uintptr_t)(pd + 0x18)) *(uint16_t*)(uintptr_t)(pd + 0x18) = (uint16_t)r;
        MEM32(pd + 8) |= 0x10000, MEM32(pd + 0x10) |= 0x10000;
    }
    if (l > 32) {
        if (l > *(uint16_t*)(uintptr_t)(pd + 0x1A)) *(uint16_t*)(uintptr_t)(pd + 0x1A) = (uint16_t)l;
        MEM32(pd + 8) |= 0x20000, MEM32(pd + 0x10) |= 0x20000;
    }
    static int sx = 1 << 20, sr = -1, sl = -1;   /* what the game now reads, when it changes */
    int nx = *(int16_t*)(uintptr_t)(pd + 0x1C), nr = *(uint16_t*)(uintptr_t)(pd + 0x18), nl = *(uint16_t*)(uintptr_t)(pd + 0x1A);
    if (nx != sx || nr != sr || nl != sl)
        printf("[pad] the game's pad: x1 %d, R %d, L %d, on %05X\n", sx = nx, sr = nr, sl = nl, MEM32(pd + 8));
}
