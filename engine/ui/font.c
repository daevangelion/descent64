/* SPDX-License-Identifier: MIT */
/* Allocation-free 5x7 bitmap font drawn through d64_gpu_2d_fill. */
#include "d64/gpu.h"
#include "engine/ui/font.h"

typedef struct {
    char c;
    uint8_t rows[7];
} glyph_t;

static const glyph_t glyphs[] = {
    {'A',{14,17,17,31,17,17,17}}, {'B',{30,17,17,30,17,17,30}},
    {'C',{15,16,16,16,16,16,15}}, {'D',{30,17,17,17,17,17,30}},
    {'E',{31,16,16,30,16,16,31}}, {'F',{31,16,16,30,16,16,16}},
    {'G',{15,16,16,23,17,17,15}}, {'H',{17,17,17,31,17,17,17}},
    {'I',{31,4,4,4,4,4,31}},      {'J',{7,2,2,2,2,18,12}},
    {'K',{17,18,20,24,20,18,17}}, {'L',{16,16,16,16,16,16,31}},
    {'M',{17,27,21,21,17,17,17}}, {'N',{17,25,21,19,17,17,17}},
    {'O',{14,17,17,17,17,17,14}}, {'P',{30,17,17,30,16,16,16}},
    {'Q',{14,17,17,17,21,18,13}}, {'R',{30,17,17,30,20,18,17}},
    {'S',{15,16,16,14,1,1,30}},   {'T',{31,4,4,4,4,4,4}},
    {'U',{17,17,17,17,17,17,14}}, {'V',{17,17,17,17,17,10,4}},
    {'W',{17,17,17,21,21,27,17}}, {'X',{17,17,10,4,10,17,17}},
    {'Y',{17,17,10,4,4,4,4}},     {'Z',{31,1,2,4,8,16,31}},
    {'0',{14,17,19,21,25,17,14}}, {'1',{4,12,4,4,4,4,14}},
    {'2',{14,17,1,2,4,8,31}},     {'3',{30,1,1,14,1,1,30}},
    {'4',{2,6,10,18,31,2,2}},     {'5',{31,16,16,30,1,1,30}},
    {'6',{14,16,16,30,17,17,14}}, {'7',{31,1,2,4,8,8,8}},
    {'8',{14,17,17,14,17,17,14}}, {'9',{14,17,17,15,1,1,14}},
    {'-',{0,0,0,31,0,0,0}},       {':',{0,4,0,0,0,4,0}},
    {'.',{0,0,0,0,0,6,6}},        {'/',{1,2,4,8,16,0,0}},
    {',',{0,0,0,0,0,4,8}},        {'!',{4,4,4,4,4,0,4}},
    {'?',{14,17,1,2,4,0,4}},      {'(',{2,4,8,8,8,4,2}},
    {')',{8,4,2,2,2,4,8}},        {'>',{16,8,4,2,4,8,16}},
    {'<',{1,2,4,8,4,2,1}},        {'+',{0,4,4,31,4,4,0}}
};

static const glyph_t *find_glyph(char c)
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    for (unsigned i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); ++i) {
        if (glyphs[i].c == c)
            return &glyphs[i];
    }
    return 0;
}

int d64_font_width(int scale, const char *text)
{
    int len = 0;
    if (!text || scale <= 0)
        return 0;
    while (text[len])
        len++;
    return len > 0 ? (len * 6 - 1) * scale : 0;
}

void d64_font_draw(int x, int y, int scale, uint16_t rgba5551, const char *text)
{
    if (!text || scale <= 0)
        return;
    for (; *text; ++text) {
        const glyph_t *g = find_glyph(*text);
        if (g) {
            for (int r = 0; r < 7; ++r) {
                for (int col = 0; col < 5; ++col) {
                    if (g->rows[r] & (1u << (4 - col)))
                        d64_gpu_2d_fill(x + col * scale, y + r * scale, scale, scale, rgba5551);
                }
            }
        }
        x += 6 * scale;
    }
}

void d64_font_draw_shadow(int x, int y, int scale, uint16_t rgba5551, const char *text)
{
    if (!text || scale <= 0)
        return;
    d64_font_draw(x + 1, y + 1, scale, 0x0001u, text);
    d64_font_draw(x, y, scale, rgba5551, text);
}

void d64_font_draw_centered(int cx, int y, int scale, uint16_t rgba5551, const char *text)
{
    int w = d64_font_width(scale, text);
    d64_font_draw_shadow(cx - w / 2, y, scale, rgba5551, text);
}
