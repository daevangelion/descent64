/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_UI_FONT_H
#define D64_ENGINE_UI_FONT_H

#include <stdint.h>

int  d64_font_width(int scale, const char *text);
void d64_font_draw(int x, int y, int scale, uint16_t rgba5551, const char *text);
void d64_font_draw_shadow(int x, int y, int scale, uint16_t rgba5551, const char *text);
void d64_font_draw_centered(int cx, int y, int scale, uint16_t rgba5551, const char *text);

#endif
