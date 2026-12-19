// vga.h - Text, hint and last-move overlay of the VGA board (vga_board.v)
//
// The screen is 80 x 30 characters (8 x 16 pixels) of text, with the 8x8
// Othello board on top of it while it is shown: the board covers rows 1-28,
// columns 12-67, so row 0, row 29 and the 12 columns on either side stay
// visible. With the board hidden (vga_show_board(0, ...)) the whole screen is text.
// Characters are ASCII 32-126 and half-width katakana (JIS X 0201 0xA1-0xDF);
// VGA_YELLOW draws one yellow instead of white. Strings are UTF-8: write the
// katakana in half-width form (U+FF61-FF9F, e.g. "ｵｾﾛ"), each one a column.
// See board_io.v for the registers.
#ifndef VGA_H
#define VGA_H

#include <stdint.h>

#define VGA_HINT_LO (*(volatile uint32_t *)0x80000044u)
#define VGA_HINT_HI (*(volatile uint32_t *)0x80000048u)
#define VGA_CTRL    (*(volatile uint32_t *)0x8000004Cu)
#define VGA_LAST    (*(volatile uint32_t *)0x80000050u)
#define VGA_TEXT    ((volatile uint8_t *)0x80001000u)   // white
#define VGA_TEXT_HI ((volatile uint8_t *)0x80002000u)   // yellow

// Called from many places: kept out of line so each call is a call, not a
// copy of the loop (static functions a program does not use are dropped).
#define VGA_FN static __attribute__((noinline, unused))

#define VGA_COLS   80
#define VGA_ROWS   30
#define VGA_YELLOW 0x80            // attr: any non-zero value draws yellow

// c is a character code of the font (ASCII, or katakana 0xA1-0xDF)
VGA_FN void vga_putc(int col, int row, int c, int attr)
{
    if (col >= 0 && col < VGA_COLS && row >= 0 && row < VGA_ROWS)
        (attr ? VGA_TEXT_HI : VGA_TEXT)[row * 128 + col] = (uint8_t)c;
}

// The next character of the UTF-8 string *ps as a character code, moving *ps
// past it: ASCII as it is, half-width katakana U+FF61-FF9F (EF BD A1-BF,
// EF BE 80-9F) as 0xA1-0xDF, anything else as '?'
VGA_FN int vga_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    if (s[0] < 0x80u) {
        *ps += 1;
        return s[0];
    }
    if (s[0] == 0xEFu && s[1] == 0xBDu && s[2] >= 0xA1u && s[2] <= 0xBFu) {
        *ps += 3;
        return s[2];
    }
    if (s[0] == 0xEFu && s[1] == 0xBEu && s[2] >= 0x80u && s[2] <= 0x9Fu) {
        *ps += 3;
        return s[2] + 0x40;
    }
    int n = 1;
    while ((s[n] & 0xC0u) == 0x80u)    // the rest of the sequence (stops at '\0')
        n++;
    *ps += n;
    return '?';
}

// Writes s from (col, row) on, cut at the right edge; returns the next column
VGA_FN int vga_puts(int col, int row, const char *s, int attr)
{
    while (*s && col < VGA_COLS)
        vga_putc(col++, row, vga_next(&s), attr);
    return col;
}

// How many columns s takes
VGA_FN int vga_width(const char *s)
{
    int n = 0;
    while (*s) {
        vga_next(&s);
        n++;
    }
    return n;
}

// Blanks n characters from (col, row)
VGA_FN void vga_blank(int col, int row, int n)
{
    while (n-- > 0)
        vga_putc(col++, row, ' ', 0);
}

VGA_FN void vga_clear(void)
{
    for (int row = 0; row < VGA_ROWS; row++)
        vga_blank(0, row, VGA_COLS);
}

// on: the board over the text. red_green: its stones red and green (on a
// blue board) instead of black and white
static inline void vga_show_board(int on, int red_green)
{
    VGA_CTRL = (on ? 1u : 0u) | (red_green ? 2u : 0u);
}

// Squares to mark with a yellow dot (same numbering as the stone bitmaps)
static inline void vga_hints(uint64_t squares)
{
    VGA_HINT_LO = (uint32_t)squares;
    VGA_HINT_HI = (uint32_t)(squares >> 32);
}

// The stone to mark with a red dot, or -1 for none
static inline void vga_last_move(int sq)
{
    VGA_LAST = (sq >= 0) ? (0x40u | (uint32_t)sq) : 0u;
}

#endif // VGA_H
