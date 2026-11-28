/* pad.h - the Xbox pad on the game's controls (pad.c). */
#pragma once
#include <stdint.h>
#include <windows.h>

extern int ct_pad_on;          /* 0: no pad (--no-pad, [crazytaxi] pad=0, the F10 menu) */

void ct_pad_keys(uint8_t* keys, DWORD n);   /* its buttons as the game's keys, into a DIK state */
void ct_pad_script(double at_s, unsigned buttons, double lx, double rt, double lt, DWORD ms);
