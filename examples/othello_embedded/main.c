// =============================================================================
// main.c - Othello against the AI or between two people, played through a
// USB keyboard on the Dock's USB-A port, and UART
// =============================================================================
// A menu before every game (see setup_game) chooses the game: against the AI
// at one of six levels, or two people taking turns on the same keyboards;
// against the AI, whether you move first (Black) or second (White); and
// whether the sides are called Red / Green or Black / White. Black always
// moves first. The names change the UART output and the stones on the VGA
// (red and green, or black and white); the LED matrix shows the two sides in
// its two colors as before.
//
// Type the square on the USB keyboard as a letter a-h and a number 1-8,
// e.g. "d3" (Backspace cancels the letter). The 8x8 matrix keyboard is no
// longer wired (fpga_top reads its columns as no key pressed), but its code
// stays: key N places a stone on square N-1 (row-major, sq = row*8 + col),
// which the testbenches use. usb_keyboard.v
// reports each key as an index 0-63 (see the table at its top); read_move()
// picks out the letter and number keys from those indexes.
// Board and status are printed over UART - connect with tools/uart_monitor.ps1 -
// and shown on a VGA monitor (vga_board.v): the menu as a full screen of
// text, the game as the board with the moves you can make (yellow dots), the
// last move (red dot), the disc counts, the AI's search and a status line.
//
// The six AI levels (menu keys 1-6):
//   1 Settai - for kids at the school festival: picks from the worst third of
//              its moves and never takes a corner unless forced.
//   2 Easy   - plays a random legal move.
//   3 Medium - picks from the best third of its moves (1-ply evaluation).
//   4 Hard   - alpha-beta search, depth 2.
//   5 Expert - iterative deepening on both harts, within the time per move
//              chosen in the menu (key 10): depth 1, 2, 3, ... until the time
//              is up, then the best move of the deepest finished depth, or
//              of the moves already read at the next depth ("depth 5+").
//              Near the end it reads to the end of the game.
//   6 Expert, 1 hart - the same on hart 0 alone, to compare the depth reached.
// After reset: level 1, you move first, Red / Green, 3 s per move.
//
// A PC can play the AI over the UART with the Reversi UART Protocol (RUP
// draft v0.2, rup.c): menu key 11, or a PC sending SB / SW (or BO) at any
// time - at the menu, during a game here (which is then dropped, not counted)
// or on its game over screen. In this PC mode the UART carries protocol lines only; the game is shown
// on the VGA and the LED matrix. The AI plays at the level of menu key 12
// (5 Expert after reset) with the time per move of key 10. After the game
// (EB / EW / ED from the PC) it waits for the next SB / SW; a key press then
// goes back to the menu.
//
// Hart 1 runs search_hart_main() and takes part in the searches of levels 4
// and 5: the two harts share out the moves (see search.c). With the same time
// level 5 gets further than level 6; each AI move prints the depth it
// finished and how long it took.
//
// Build (hart 1 needs link_mp.ld; the search stack wants more than the
// default 4 KB per hart: about 300 bytes per ply, see MAX_SEARCH_DEPTH):
//   riscv64-unknown-elf-gcc -march=rv32imac_zicsr -mabi=ilp32 -O2 -nostdlib
//     -nostartfiles -I examples -T tools/link_mp.ld
//     -Wl,--defsym=__hart_stack_size=0x3000 tools/crt0.S
//     examples/othello_embedded/{main,othello,evaluate,search,rup}.c -lgcc
//     -o examples/othello_embedded/othello.elf
// =============================================================================
#include "othello.h"
#include "evaluate.h"
#include "search.h"
#include "uart.h"
#include "csr.h"
#include "mp.h"
#include "vga.h"
#include "rup.h"
#include <stdint.h>

#define MMIO_KBD_ROW (*(volatile uint32_t *)0x80000028u)
#define MMIO_KBD_COL (*(volatile uint32_t *)0x8000002Cu)

// USB keyboard event register (board_io.v / usb_keyboard.v).
// read: bit 9 = connected, bit 8 = event waiting, bits 5:0 = key index
// (0 = a1, 1 = b1, ... 8 = a2, ... 63 = h8). write: consume the event.
#define MMIO_USBKEY     (*(volatile uint32_t *)0x80000040u)
#define USBKEY_VALID    0x100u
#define USBKEY_INDEX    0x3Fu

// 8x8 bicolor LED matrix (Lite-On LTP-12188M-07). Black stones are shown
// green, white stones red. Hardware (led_matrix.v) scans the display on
// its own once written, so this never needs attention again after a store.
#define MMIO_LED_GREEN_LO (*(volatile uint32_t *)0x80000030u)
#define MMIO_LED_GREEN_HI (*(volatile uint32_t *)0x80000034u)
#define MMIO_LED_RED_LO   (*(volatile uint32_t *)0x80000038u)
#define MMIO_LED_RED_HI   (*(volatile uint32_t *)0x8000003Cu)

#define KBD_ROWS 8
#define KBD_COLS 8
#define KBD_IDLE 0xFFu

// Deepest search of the timed levels. Each ply puts one negamax frame on the
// stack (288 bytes), so with the 12 KB stacks (see the build line above) this
// leaves room for passes and the evaluation below the deepest one.
#define MAX_SEARCH_DEPTH 20

// AI levels. depth 0 = no search, choose with find_weak_move(pick); depth
// TIMED = iterative deepening within think_s seconds; otherwise
// find_best_move at that depth. On `harts` harts.
#define LEVEL_COUNT 6
#define TIMED       (-1)

typedef struct {
    const char *name;       // on the UART
    const char *kana;       // on the screen, without the number
    WeakPick pick;
    int depth;
    int harts;
} LevelDef;

static const LevelDef levels[LEVEL_COUNT] = {
    { "1 Settai (for kids)", "ｾｯﾀｲ (ｺﾄﾞﾓﾑｹ)", PICK_WORST,  0,     1 },
    { "2 Easy",              "ｶﾝﾀﾝ",          PICK_RANDOM, 0,     1 },
    { "3 Medium",            "ﾌﾂｳ",           PICK_GOOD,   0,     1 },
    { "4 Hard",              "ﾑｽﾞｶｼｲ",        PICK_GOOD,   2,     2 },
    { "5 Expert",            "ｴｷｽﾊﾟｰﾄ",       PICK_GOOD,   TIMED, 2 },
    { "6 Expert, 1 hart",    "ｴｷｽﾊﾟｰﾄ 1ﾊｰﾄ",  PICK_GOOD,   TIMED, 1 },
};

// Time per move of the timed levels, chosen in the menu (key 10). 50 s keeps
// within a one-minute-per-move rule with room for the move to be played.
static const int think_choices[] = { 1, 3, 10, 30, 50 };
#define THINK_CHOICES (int)(sizeof think_choices / sizeof think_choices[0])
static int think_idx = 1;     // 3 s after reset

// The clock of the timed search (search.c)
uint32_t search_time_us(void)
{
    return (uint32_t)timer_now();
}

// The game set up by the menu (setup_game). Plain statics: back to the
// defaults after a reset.
static int level = 0;         // index into levels[]; level 1 after reset
static int two_players = 0;   // 1: two people, no AI
static int human_black = 1;   // against the AI: 1 = you move first (Black)
static int black_white = 0;   // 0: sides called Red / Green, 1: Black / White

// PC mode (RUP, menu key 11): the level the AI plays the PC at (menu key 12),
// and while a PC game is on, which side the AI has
static int rup_level = 4;     // 5 Expert after reset
static int rup_active = 0;    // 1: in PC mode
static int rup_cpu_black = 1; // in PC mode: 1 = the AI is Black

static const char *side_name(int is_black)
{
    if (black_white)
        return is_black ? "Black" : "White";
    return is_black ? "Red" : "Green";
}

// The same for the screen
static const char *side_kana(int is_black)
{
    if (black_white)
        return is_black ? "ｸﾛ" : "ｼﾛ";
    return is_black ? "ｱｶ" : "ﾐﾄﾞﾘ";
}

// Random numbers for levels 1-3. There is no timer, so entropy comes from
// how long the player takes to press each key (see wait_key_press). The state
// lives in .noinit so it also carries over across resets.
static uint32_t rng_state __attribute__((section(".noinit")));

static void rng_mix(uint32_t v)
{
    rng_state = (rng_state ^ v) * 0x9E3779B1u + 0x7F4A7C15u;
}

static uint32_t rng_next(void)
{
    uint32_t x = rng_state;
    if (x == 0u) {
        x = 0x2545F491u;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static void delay(volatile uint32_t cycles)
{
    while (cycles-- > 0u) {
        /* busy wait: let the row line settle before reading columns */
    }
}

// Scans the matrix once. Returns the pressed key as 1-64, or 0 if none.
static uint32_t keyboard_scan(void)
{
    uint32_t key = 0;

    for (uint32_t row = 0; row < KBD_ROWS; row++) {
        MMIO_KBD_ROW = (~(1u << row)) & KBD_IDLE;
        delay(50u);

        uint32_t col = MMIO_KBD_COL & KBD_IDLE;
        if (col != KBD_IDLE) {
            for (uint32_t c = 0; c < KBD_COLS; c++) {
                if ((col & (1u << c)) == 0u) {
                    key = row * KBD_COLS + c + 1u;
                    break;
                }
            }
            break;
        }
    }

    MMIO_KBD_ROW = KBD_IDLE;
    return key;
}

static uint32_t keyboard_scan_debounced(void)
{
    static uint32_t last_key = 0;
    uint32_t key = keyboard_scan();

    if (key == last_key) {
        return key;
    }

    delay(3000u);
    if (keyboard_scan() == key) {
        last_key = key;
        return key;
    }

    return last_key;
}

// Takes one pending USB keyboard event and returns it as key index + 1
// (1-64), or 0 if none is waiting. The hardware already turns each press into
// exactly one event, so no debouncing is needed here.
static uint32_t usb_key_take(void)
{
    uint32_t ev = MMIO_USBKEY;
    if ((ev & USBKEY_VALID) == 0u) {
        return 0;
    }
    MMIO_USBKEY = 0u;

    return (ev & USBKEY_INDEX) + 1u;
}

// Drops USB key presses made while the AI was thinking or the board was
// being printed, so they aren't taken as the next move. Called once per turn
// (not per key), so the second letter of a typed square isn't lost.
static void usb_key_flush(void)
{
    while (usb_key_take() != 0u) {
    }
}

// usb_keyboard.v key indexes of the keys used to type a square like "d3".
#define USBIDX_DIGIT1    12 // keys 1..8 are indexes 12..19
#define USBIDX_BACKSPACE 25

// Column 0-7 for letter keys A-H, else -1.
static int usb_letter_col(int idx)
{
    switch (idx) {
    case 38: return 0; // A
    case 54: return 1; // B
    case 52: return 2; // C
    case 40: return 3; // D
    case 28: return 4; // E
    case 41: return 5; // F
    case 42: return 6; // G
    case 43: return 7; // H
    default: return -1;
    }
}

// Row 0-7 for number keys 1-8, else -1.
static int usb_digit_row(int idx)
{
    if (idx >= USBIDX_DIGIT1 && idx < USBIDX_DIGIT1 + 8) {
        return idx - USBIDX_DIGIT1;
    }
    return -1;
}

// Blocks until a key transitions from "released" to "pressed" on the matrix
// keyboard, or a key is pressed on the USB keyboard, then returns it (1-64):
// a matrix key number, or a USB key index + 1 (*from_usb tells which).
// Used for turn input so a held key isn't read twice.
// The number of polls until the press feeds the random number generator.
// Returns 0 instead as soon as a PC starts a game over the UART (SB / SW / BO,
// see rup_start_pending); the line stays queued for rup_session.
static int wait_key_press(int *from_usb)
{
    uint32_t spins = 0;
    uint32_t prev = keyboard_scan_debounced();
    for (;;) {
        spins++;
        if (rup_start_pending())
            return 0;
        uint32_t usb = usb_key_take();
        if (usb != 0u) {
            rng_mix(spins ^ (usb << 24));
            *from_usb = 1;
            return (int)usb;
        }
        uint32_t key = keyboard_scan_debounced();
        if (key != 0 && prev == 0) {
            rng_mix(spins ^ (key << 24));
            *from_usb = 0;
            return (int)key;
        }
        prev = key;
    }
}

// Stones only: legal moves are shown on UART, not here. Lighting both colors
// of one dot for orange came out too faint with the 1/64-duty scan.
static void update_led_matrix(Bitboard black, Bitboard white)
{
    MMIO_LED_GREEN_LO = (uint32_t)(black & 0xFFFFFFFFu);
    MMIO_LED_GREEN_HI = (uint32_t)(black >> 32);
    MMIO_LED_RED_LO   = (uint32_t)(white & 0xFFFFFFFFu);
    MMIO_LED_RED_HI   = (uint32_t)(white >> 32);
}

// Running totals of your games against the AI, per level, moving first and
// second together (two-player games are not counted). Kept in .noinit, which
// crt0.S doesn't clear, so the totals survive a reset (S1 or holding Space)
// as long as the board stays powered. At power-up the RAM holds zeros or
// leftovers, so the magic word and check value decide whether it is valid.
#define STATS_MAGIC 0x0751A75Cu

typedef struct {
    uint32_t wins;
    uint32_t losses;
    uint32_t draws;
} LevelStats;

typedef struct {
    uint32_t magic;
    LevelStats lv[LEVEL_COUNT];
    uint32_t check;
} GameStats;

static GameStats stats __attribute__((section(".noinit")));

static uint32_t stats_check(void)
{
    uint32_t c = STATS_MAGIC;
    for (int i = 0; i < LEVEL_COUNT; i++) {
        c = ((c << 7) | (c >> 25)) ^ stats.lv[i].wins ^ (stats.lv[i].losses << 10)
            ^ (stats.lv[i].draws << 20);
    }
    return c;
}

static void stats_init(void)
{
    if (stats.magic != STATS_MAGIC || stats.check != stats_check()) {
        stats.magic = STATS_MAGIC;
        for (int i = 0; i < LEVEL_COUNT; i++) {
            stats.lv[i].wins   = 0;
            stats.lv[i].losses = 0;
            stats.lv[i].draws  = 0;
        }
        stats.check = stats_check();
    }
}

static void print_score(Bitboard black, Bitboard white)
{
    printf("%s: %d  %s: %d\n", side_name(1), popcount(black), side_name(0), popcount(white));
}

static void print_result(Bitboard black, Bitboard white)
{
    int bc = popcount(black), wc = popcount(white);
    printf("\n=== Game over ===\n");
    print_score(black, white);
    if (bc != wc)
        printf("%s wins!\n", side_name(bc > wc));
    else
        uart_print("Draw.\n");
    if (two_players)
        return;

    // Against the AI: count it from your side
    LevelStats *st = &stats.lv[level];
    int mine = human_black ? bc : wc;
    int ai   = human_black ? wc : bc;
    if (mine > ai)
        st->wins++;
    else if (ai > mine)
        st->losses++;
    else
        st->draws++;
    stats.check = stats_check();

    // Win rate in tenths of a percent, rounded; draws count as games, not wins.
    uint32_t games = st->wins + st->losses + st->draws;
    uint32_t rate10 = (st->wins * 1000u + games / 2u) / games;
    printf("%s total: %d games  Win %d / Lose %d / Draw %d  Win rate: %d.%d%%\n",
           levels[level].name, (int)games, (int)st->wins, (int)st->losses,
           (int)st->draws, (int)(rate10 / 10u), (int)(rate10 % 10u));
}

// -----------------------------------------------------------------------------
// The VGA screen (see vga.h for the layout)
// -----------------------------------------------------------------------------
// Lines are built here and then sent to the UART, the screen or both. The
// UART is in English (line, l_*) and the screen in katakana (vline, v_*):
// UTF-8, up to 3 bytes a column (see vga.h).
static char line[84];
static int  line_len;
static char vline[244];
static int  vline_len;

static __attribute__((noinline)) int b_str(char *b, int n, int max, const char *s)
{
    while (*s && n < max)
        b[n++] = *s++;
    b[n] = '\0';
    return n;
}

static __attribute__((noinline)) int b_int(char *b, int n, int max, int v)
{
    char d[12];
    int k = 0;
    unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
    do {
        d[k++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u);
    if (v < 0)
        d[k++] = '-';
    while (k > 0 && n < max)
        b[n++] = d[--k];
    b[n] = '\0';
    return n;
}

static void l_clear(void)         { line_len = 0; line[0] = '\0'; }
static void l_str(const char *s)  { line_len = b_str(line, line_len, 80, s); }
static void l_int(int v)          { line_len = b_int(line, line_len, 80, v); }
static void v_clear(void)         { vline_len = 0; vline[0] = '\0'; }
static void v_str(const char *s)  { vline_len = b_str(vline, vline_len, 240, s); }
static void v_int(int v)          { vline_len = b_int(vline, vline_len, 240, v); }

// Seconds with three decimals, from milliseconds
static void v_secs(uint32_t ms)
{
    v_int((int)(ms / 1000u));
    char frac[5] = { '.', (char)('0' + ms / 100u % 10u), (char)('0' + ms / 10u % 10u),
                     (char)('0' + ms % 10u), '\0' };
    v_str(frac);
}

// line to the UART, and vline to the screen at (col, row)
static __attribute__((noinline)) void l_say(int col, int row, int attr)
{
    uart_print(line);
    uart_print("\n");
    vga_puts(col, row, vline, attr);
}

// vline as the status line at the bottom of the screen (row 29)
static __attribute__((noinline)) void screen_status(int attr)
{
    vga_blank(0, VGA_ROWS - 1, VGA_COLS);
    vga_puts(0, VGA_ROWS - 1, vline, attr);
}

// Left panel: both sides with their disc counts, the one to move marked
static void screen_counts(Bitboard black, Bitboard white, int to_move_black, int game_over)
{
    for (int side = 1; side >= 0; side--) {
        int row = side ? 3 : 7;
        int to_move = !game_over && (side == to_move_black);
        v_clear();
        v_str(to_move ? ">" : " ");
        v_str(side_kana(side));
        if (rup_active)
            v_str(side == rup_cpu_black ? " AI" : " PC");
        else if (!two_players)
            v_str(side == human_black ? " ｱﾅﾀ" : " AI");
        vga_blank(0, row, 12);
        vga_puts(0, row, vline, to_move ? VGA_YELLOW : 0);
        v_clear();
        v_str(" ");
        v_int(popcount(side ? black : white));
        v_str("ｺ");
        vga_blank(0, row + 1, 12);
        vga_puts(0, row + 1, vline, 0);
    }
}

// Right panel: the last move, and for the AI's how deep and how long it read
static void screen_last_move(int is_black, int sq, const SearchResult *ai, uint32_t ms)
{
    for (int row = 3; row <= 8; row++)
        vga_blank(68, row, 12);
    vga_puts(68, 3, "ﾁｮｸｾﾞﾝﾉ ﾃ", VGA_YELLOW);
    char buf[3];
    square_to_str(sq, buf);
    v_clear();
    v_str(side_kana(is_black));
    v_str(" ");
    v_str(buf);
    vga_puts(68, 4, vline, 0);
    if (ai && ai->depth_reached > 0 && levels[rup_active ? rup_level : level].depth != 0) {
        v_clear();
        v_str("ﾖﾐ ");
        v_int(ai->depth_reached);
        v_str(ai->partial ? "+" : "");
        vga_puts(68, 6, vline, 0);
    }
    if (ai) {
        v_clear();
        v_secs(ms);
        v_str("ﾋﾞｮｳ");
        vga_puts(68, 7, vline, 0);
    }
    vga_last_move(sq);
}

// Left panel, rows 18-25: your record at this level against the AI (the
// totals of print_result; draws count as games, not wins)
static void screen_stats(void)
{
    static const char *const label[3] = { "ｶﾁ    ", "ﾏｹ    ", "ﾋｷﾜｹ  " };
    const LevelStats *st = &stats.lv[level];
    uint32_t n[3] = { st->wins, st->losses, st->draws };
    uint32_t games = n[0] + n[1] + n[2];
    for (int row = 18; row <= 25; row++)
        vga_blank(0, row, 10);
    vga_puts(0, 18, "ｾｲｾｷ", VGA_YELLOW);
    v_clear();
    v_str("ﾀｲｾﾝ  ");
    v_int((int)games);
    vga_puts(0, 19, vline, 0);
    for (int i = 0; i < 3; i++) {
        v_clear();
        v_str(label[i]);
        v_int((int)n[i]);
        vga_puts(0, 20 + i, vline, 0);
    }
    vga_puts(0, 24, "ｼｮｳﾘﾂ", 0);
    v_clear();
    if (games) {
        uint32_t rate10 = (n[0] * 1000u + games / 2u) / games;
        v_int((int)(rate10 / 10u));
        v_str(".");
        v_int((int)(rate10 % 10u));
        v_str("%");
    } else {
        v_str("-");
    }
    vga_puts(0, 25, vline, 0);
}

// s word-wrapped into the left panel (columns 0-9) from row on; returns the
// next row
static int panel_text(int row, const char *s)
{
    for (;;) {
        while (*s == ' ')
            s++;
        if (*s == '\0')
            return row;
        // Up to 10 characters, cut after the last whole word that fits
        const char *p = s, *cut = 0;
        for (int n = 0; *p && n < 10; n++) {
            vga_next(&p);
            if (*p == ' ' || *p == '\0')
                cut = p;
        }
        if (cut == 0)
            cut = p;
        for (int col = 0; s < cut; col++)
            vga_putc(col, row, vga_next(&s), 0);
        row++;
    }
}

// The empty board of a new game: the title, the coordinates and the game
// chosen in the menu around it
static void screen_new_game(void)
{
    vga_clear();
    vga_hints(0);
    vga_last_move(-1);
    vga_show_board(1, !black_white);
    vga_puts(0, 0, "ｵｾﾛ", VGA_YELLOW);
    // a-h on row 0 over the middle of each column (x 96 + 56 c + 28 is text
    // column 15 + 7 c), 1-8 in column 10 beside each row (y 16 + 56 r + 28,
    // in text row (44 + 56 r) / 16)
    for (int i = 0; i < 8; i++) {
        vga_putc(15 + 7 * i, 0, (char)('a' + i), 0);
        vga_putc(10, (44 + 56 * i) / 16, (char)('1' + i), 0);
    }
    // The game, in the left panel under the disc counts
    if (two_players && !rup_active) {
        panel_text(10, "ﾌﾀﾘﾃﾞ ﾀｲｾﾝ");
    } else {
        int lv = rup_active ? rup_level : level;
        v_clear();
        v_str("ﾚﾍﾞﾙ ");
        v_int(lv + 1);
        vga_puts(0, 10, vline, 0);
        int row = panel_text(11, levels[lv].kana);
        if (levels[lv].depth == TIMED) {
            v_clear();
            v_str("1ﾃ ");
            v_int(think_choices[think_idx]);
            v_str("ﾋﾞｮｳ");
            vga_puts(0, row++, vline, 0);
        }
        if (rup_active)
            panel_text(row + 1, "PC ﾀｲｾﾝ (UART)");
        else
            screen_stats();
    }
}

// A key from wait_key_press as a menu number: matrix keys as they are (1-64),
// on a USB keyboard F1-F12 as 1-12, the number keys 1-9 as 1-9 and 0 as 10.
// Any other key gives 0.
static int menu_number(int key, int from_usb)
{
    if (!from_usb)
        return key;
    int idx = key - 1;
    if (idx < 12)
        return idx + 1;                             // F1-F12
    if (idx >= USBIDX_DIGIT1 && idx < USBIDX_DIGIT1 + 9)
        return idx - USBIDX_DIGIT1 + 1;             // 1-9
    if (idx == USBIDX_DIGIT1 + 9)
        return 10;                                  // 0
    return 0;
}

// The menu before every game. Keys 1-7 choose the game and start it, 8 to 10
// and 12 change a setting and show the menu again, any other key starts the
// game as shown. Returns 1 for PC mode (key 11, or a PC sending SB / SW and
// the like over the UART), else 0.
static int setup_game(void)
{
    for (;;) {
        // The same lines on the UART and, as a full screen of text, the VGA
        vga_show_board(0, 0);
        vga_clear();
        vga_puts(38, 3, "ｵｾﾛ", VGA_YELLOW);
        uart_print("\n=== New game ===\n");
        int row = 6;
        for (int i = 0; i < LEVEL_COUNT; i++) {
            l_clear();
            l_str("  ");
            l_int(i + 1);
            l_str("  vs AI, level ");
            l_str(levels[i].name);
            v_clear();
            v_str("  ");
            v_int(i + 1);
            v_str("  AI ﾄ ﾀｲｾﾝ  ﾚﾍﾞﾙ");
            v_int(i + 1);
            v_str(" ");
            v_str(levels[i].kana);
            l_say(14, row++, 0);
        }
        l_clear();
        l_str("  7  Two players");
        v_clear();
        v_str("  7  ﾌﾀﾘﾃﾞ ﾀｲｾﾝ");
        l_say(14, row++, 0);
        row++;
        l_clear();
        l_str("  8  Against the AI you move: ");
        l_str(human_black ? "first" : "second");
        v_clear();
        v_str("  8  AI ﾄﾉ ﾀｲｾﾝﾃﾞ ｱﾅﾀﾊ: ");
        v_str(human_black ? "ｾﾝﾃ" : "ｺﾞﾃ");
        l_say(14, row++, 0);
        l_clear();
        l_str("  9  Sides: ");
        l_str(black_white ? "Black / White" : "Red / Green");
        v_clear();
        v_str("  9  ｲｼﾉ ｲﾛ: ");
        v_str(black_white ? "ｸﾛ / ｼﾛ" : "ｱｶ / ﾐﾄﾞﾘ");
        l_say(14, row++, 0);
        l_clear();
        l_str(" 10  Time per move at levels 5 and 6: ");
        l_int(think_choices[think_idx]);
        l_str(" s");
        v_clear();
        v_str(" 10  ﾚﾍﾞﾙ5･6ﾉ 1ﾃﾉ ｼﾞｶﾝ: ");
        v_int(think_choices[think_idx]);
        v_str("ﾋﾞｮｳ");
        l_say(14, row++, 0);
        l_clear();
        l_str(" 11  PC over UART (RUP)");
        v_clear();
        v_str(" 11  PC ﾄ UART ﾃﾞ ﾀｲｾﾝ (RUP)");
        l_say(14, row++, 0);
        l_clear();
        l_str(" 12  Level against the PC: ");
        l_str(levels[rup_level].name);
        v_clear();
        v_str(" 12  PC ﾄﾉ ﾀｲｾﾝﾉ ﾚﾍﾞﾙ: ");
        v_int(rup_level + 1);
        v_str(" ");
        v_str(levels[rup_level].kana);
        l_say(14, row++, 0);
        row++;
        l_clear();
        l_str("(other keys: ");
        v_clear();
        v_str("(ﾎｶﾉ ｷｰ: ");
        if (two_players) {
            l_str("two players)");
            v_str("ﾌﾀﾘﾃﾞ ﾀｲｾﾝ)");
        } else {
            l_str("vs AI, level ");
            l_str(levels[level].name);
            l_str(")");
            v_str("AI ﾄ ﾀｲｾﾝ  ﾚﾍﾞﾙ");
            v_int(level + 1);
            v_str(" ");
            v_str(levels[level].kana);
            v_str(")");
        }
        l_say(14, row++, VGA_YELLOW);
        l_clear();
        l_str("Choose with F1-F12, or the number keys 1-9 and 0, on a USB keyboard.");
        v_clear();
        v_str("USB ｷｰﾎﾞｰﾄﾞﾉ F1-F12 ｶ ｽｳｼﾞｷｰ 1-9･0 ﾃﾞ ｴﾗﾝﾃﾞｸﾀﾞｻｲ｡");
        l_say(8, 26, 0);

        int from_usb;
        usb_key_flush();
        int key = wait_key_press(&from_usb);
        if (key == 0)
            return 1;               // a PC sent SB / SW etc.: PC mode
        int n = menu_number(key, from_usb);
        if (n >= 1 && n <= LEVEL_COUNT) {
            level = n - 1;
            two_players = 0;
        } else if (n == 7) {
            two_players = 1;
        } else if (n == 8) {
            human_black = !human_black;
            continue;
        } else if (n == 9) {
            black_white = !black_white;
            continue;
        } else if (n == 10) {
            think_idx = (think_idx + 1) % THINK_CHOICES;
            continue;
        } else if (n == 11) {
            return 1;
        } else if (n == 12) {
            rup_level = (rup_level + 1) % LEVEL_COUNT;
            continue;
        }
        break;
    }

    if (two_players)
        printf("Two players: %s moves first.\n", side_name(1));
    else
        printf("vs AI, level %s. You are %s and move %s.\n", levels[level].name,
               side_name(human_black), human_black ? "first" : "second");
    return 0;
}

// Reads the player's move and returns a legal square. Matrix keyboard: one
// key per square (key N = square N-1). USB keyboard: type the square as a
// letter a-h then a number 1-8, e.g. "d3"; Backspace cancels the letter.
// Returns -1 if a PC starts a game over the UART instead.
static int read_move(Bitboard moves)
{
    int pending_col = -1; // letter typed on the USB keyboard, waiting for a number

    usb_key_flush();
    for (;;) {
        int from_usb;
        int key = wait_key_press(&from_usb);
        int sq;

        if (key == 0)
            return -1;

        if (!from_usb) {
            pending_col = -1;
            sq = key - 1;
            if (!(moves & (1ULL << (unsigned)sq))) {
                printf("Key %d is not a legal move. Try again.\n", key);
                continue;
            }
            return sq;
        }

        int idx = key - 1;
        int col = usb_letter_col(idx);
        int row = usb_digit_row(idx);
        if (col >= 0) {
            pending_col = col; // a second letter replaces the first
            printf("> %c_\n", 'a' + col);
            continue;
        }
        if (idx == USBIDX_BACKSPACE) {
            if (pending_col >= 0) {
                pending_col = -1;
                uart_print("> _\n");
            }
            continue;
        }
        if (row < 0 || pending_col < 0) {
            uart_print("Type a letter a-h, then a number 1-8 (e.g. d3).\n");
            continue;
        }

        sq = row * 8 + pending_col;
        pending_col = -1;
        char buf[3];
        square_to_str(sq, buf);
        if (!(moves & (1ULL << (unsigned)sq))) {
            printf("%s is not a legal move. Try again.\n", buf);
            continue;
        }
        return sq;
    }
}

// The AI's move at level lv (index into levels[]) for the side to move;
// *ms is how long it took.
static SearchResult ai_think(Bitboard black, Bitboard white, int is_black, int lv_idx,
                             uint32_t *ms)
{
    const LevelDef *lv = &levels[lv_idx];
    uint32_t t0 = (uint32_t)timer_now();     // microseconds
    SearchResult res;
    if (lv->depth == 0)
        res = find_weak_move(black, white, is_black, lv->pick, rng_next());
    else if (lv->depth == TIMED)
        res = find_best_move_timed(black, white, is_black,
                                   (uint32_t)think_choices[think_idx] * 1000000u,
                                   MAX_SEARCH_DEPTH, lv->harts);
    else
        res = find_best_move(black, white, is_black, lv->depth, lv->harts);
    *ms = ((uint32_t)timer_now() - t0) / 1000u;
    return res;
}

// -----------------------------------------------------------------------------
// PC mode: the AI against a PC over the UART (RUP, see rup.h)
// -----------------------------------------------------------------------------
// The UART carries protocol lines only, so everything here goes to the VGA
// and the LED matrix. The states are those of the spec (section 11): waiting
// for SB / SW, the AI to move, and waiting for the PC's move. A key press
// while no game is on goes back to the menu.
//
// Lines that don't fit the state: SB / SW during a game start a new game
// (the PC decides; it may have been restarted), MO / PA when it isn't the
// PC's turn and BO during a game are answered with -06 and dropped, an
// illegal MO with -05. Lines that come in while the AI is thinking are judged
// before its move goes out, so an early MO gets its -06, and the move of a
// game that SB / SW / EB / EW / ED has ended meanwhile is never sent.
// EB / EW / ED end the game; with no game on they are dropped. A PA from the
// PC is taken as it is, even if it had a move: the PC is the referee.
enum { RUP_IDLE, RUP_MY_TURN, RUP_WAIT_OPP };

// A key press (matrix or USB) since the last call, without waiting
static int key_pressed(void)
{
    static uint32_t prev = 0xFFu;   // a key down when PC mode starts is not a press
    if (usb_key_take() != 0u)
        return 1;
    uint32_t key = keyboard_scan_debounced();
    int pressed = key != 0u && prev == 0u;
    prev = key;
    return pressed;
}

static void rup_status(const char *s)
{
    v_clear();
    v_str(s);
    screen_status(VGA_YELLOW);
}

static void rup_show(Bitboard black, Bitboard white, int to_move_black, int game_over)
{
    update_led_matrix(black, white);
    screen_counts(black, white, to_move_black, game_over);
}

// The side note on the right panel (row 10): "<side> passed" and the like
static void rup_note(int is_black, const char *s)
{
    vga_blank(68, 10, 12);
    v_clear();
    v_str(side_kana(is_black));
    v_str(s);
    vga_puts(68, 10, vline, VGA_YELLOW);
}

static void rup_session(void)
{
    static const char wait_game[] = "PC ﾀｲｾﾝ (RUP): PC ｶﾗﾉ SB / SW ｦ ﾏｯﾃｲﾏｽ｡"
                                    "  ｷｰ: ﾒﾆｭｰﾆ ﾓﾄﾞﾙ";
    Bitboard black = INIT_BLACK, white = INIT_WHITE;
    Bitboard bo_black = 0, bo_white = 0;
    int have_bo = 0;            // a BO came: the next game starts from that board
    int state = RUP_IDLE;
    int have_move = 0;          // RUP_MY_TURN: res is the AI's move, not yet sent
    SearchResult res = { 0 };
    uint32_t ms = 0;

    rup_active = 1;
    rup_cpu_black = 1;
    screen_new_game();
    rup_show(black, white, 1, 1);
    rup_status(wait_game);
    usb_key_flush();
    (void)key_pressed();

    for (;;) {
        RupEvent ev;
        int have_line = rup_poll(&ev);

        if (!have_line && state == RUP_MY_TURN) {
            int me = rup_cpu_black;
            Bitboard P = me ? black : white;
            Bitboard O = me ? white : black;
            if (get_moves(P, O) == 0) {
                if (get_moves(O, P) == 0) {
                    // Neither side can move: the game is over, and the PC
                    // says so with EB / EW / ED. A PA here would come after
                    // the end.
                    state = RUP_WAIT_OPP;
                    rup_show(black, white, me, 1);
                    rup_status("ﾄﾞﾁﾗﾓ ｳﾃﾅｲ: PC ｶﾗﾉ EB / EW / ED ｦ ﾏｯﾃｲﾏｽ｡");
                    continue;
                }
                rup_send("PA");
                rup_note(me, " ﾊﾟｽ");
            } else if (!have_move) {
                rup_status("AI ｶﾞ ｶﾝｶﾞｴﾃｲﾏｽ...");
                res = ai_think(black, white, me, rup_level, &ms);
                have_move = 1;
                continue;       // first the lines that came in meanwhile
            } else {
                have_move = 0;
                Bitboard newP, newO;
                apply_move(P, O, res.square, &newP, &newO);
                black = me ? newP : newO;
                white = me ? newO : newP;
                char mo[5] = { 'M', 'O', 0, 0, 0 };
                square_to_str(res.square, mo + 2);
                rup_send(mo);
                vga_blank(68, 10, 12);
                screen_last_move(me, res.square, &res, ms);
            }
            state = RUP_WAIT_OPP;
            rup_show(black, white, !me, 0);
            rup_status("PC ﾉ ﾃｦ ﾏｯﾃｲﾏｽ｡");
            continue;
        }

        if (!have_line) {
            if (key_pressed() && state == RUP_IDLE)
                break;
            continue;
        }

        switch (ev.type) {
        case RUP_EV_SB:
        case RUP_EV_SW:
            if (have_bo) {
                black = bo_black;
                white = bo_white;
                have_bo = 0;
            } else {
                black = INIT_BLACK;
                white = INIT_WHITE;
            }
            have_move = 0;      // the move of the game this one replaces
            rup_cpu_black = ev.type == RUP_EV_SB;
            screen_new_game();
            if (rup_cpu_black) {
                state = RUP_MY_TURN;
                rup_show(black, white, 1, 0);
            } else {
                state = RUP_WAIT_OPP;
                rup_show(black, white, 1, 0);
                rup_status("PC ﾉ ﾃｦ ﾏｯﾃｲﾏｽ｡");
            }
            break;

        case RUP_EV_MO: {
            if (state != RUP_WAIT_OPP) {
                rup_send("-06");
                break;
            }
            int pc = !rup_cpu_black;
            Bitboard P = pc ? black : white;
            Bitboard O = pc ? white : black;
            if (!(get_moves(P, O) & (1ULL << (unsigned)ev.sq))) {
                rup_send("-05");
                break;
            }
            Bitboard newP, newO;
            apply_move(P, O, ev.sq, &newP, &newO);
            black = pc ? newP : newO;
            white = pc ? newO : newP;
            vga_blank(68, 10, 12);
            screen_last_move(pc, ev.sq, 0, 0);
            state = RUP_MY_TURN;
            rup_show(black, white, !pc, 0);
            break;
        }

        case RUP_EV_PA:
            if (state != RUP_WAIT_OPP) {
                rup_send("-06");
                break;
            }
            rup_note(!rup_cpu_black, " ﾊﾟｽ");
            state = RUP_MY_TURN;
            break;

        case RUP_EV_BO:
            if (state != RUP_IDLE) {
                rup_send("-06");
                break;
            }
            rup_bo_board(&bo_black, &bo_white);
            have_bo = 1;
            black = bo_black;
            white = bo_white;
            vga_last_move(-1);
            rup_show(black, white, 1, 1);
            break;

        default: {              // EB / EW / ED: the PC's verdict
            if (state == RUP_IDLE)
                break;
            state = RUP_IDLE;
            rup_show(black, white, 0, 1);
            v_clear();
            v_str("ｼｭｳｷｮｸ: ");
            if (ev.type == RUP_EV_ED) {
                v_str("ﾋｷﾜｹ｡");
            } else {
                int winner_black = ev.type == RUP_EV_EB;
                v_str(side_kana(winner_black));
                v_str(winner_black == rup_cpu_black ? " (AI) ﾉ ｶﾁ｡" : " (PC) ﾉ ｶﾁ｡");
            }
            v_str("  SB / SW ｦ ﾏｯﾃｲﾏｽ｡ ｷｰ: ﾒﾆｭｰ");
            screen_status(VGA_YELLOW);
            break;
        }
        }
    }

    rup_active = 0;
}

// Hart 1: helps hart 0 with every search (search.c).
void hart_main(unsigned int hartid)
{
    (void)hartid;
    search_hart_main();
}

int main(void)
{
    hart_start(1);
    rup_init();
    stats_init();
    uart_print("Othello AI (USB keyboard edition)\n");
    uart_print("Type a square like d3 on the USB keyboard to place a stone.\n");

    int to_pc = 0;      // a PC sent SB / SW during a game or its game over screen
    for (;;) {
        if (to_pc || setup_game()) {
            to_pc = 0;
            rup_session();
            continue;
        }
        screen_new_game();
        Bitboard black = INIT_BLACK;
        Bitboard white = INIT_WHITE;
        int current_is_black = 1;

        for (;;) {
            Bitboard P = current_is_black ? black : white;
            Bitboard O = current_is_black ? white : black;
            Bitboard moves = get_moves(P, O);

            if (moves == 0) {
                current_is_black = !current_is_black;
                Bitboard NP = current_is_black ? black : white;
                Bitboard NO = current_is_black ? white : black;
                if (get_moves(NP, NO) == 0) {
                    break; /* neither side can move: game over */
                }
                printf("%s has no legal move. Pass.\n", side_name(!current_is_black));
                vga_blank(68, 10, 12);
                v_clear();
                v_str(side_kana(!current_is_black));
                v_str(" ﾊﾟｽ");
                vga_puts(68, 10, vline, VGA_YELLOW);
                continue;
            }

            // Show the player's legal moves; none while the AI is to move
            int human_turn = two_players || (current_is_black == human_black);
            Bitboard hints = human_turn ? moves : 0;
            print_board(black, white, hints, black_white);
            update_led_matrix(black, white);
            print_score(black, white);
            vga_hints(hints);
            screen_counts(black, white, current_is_black, 0);

            if (human_turn) {
                l_clear();
                v_clear();
                if (two_players) {
                    l_str(side_name(current_is_black));
                    l_str(" to move.");
                    v_str(side_kana(current_is_black));
                    v_str("ﾉ ﾊﾞﾝﾃﾞｽ｡");
                } else {
                    l_str("Your move (");
                    l_str(side_name(current_is_black));
                    l_str(").");
                    v_str("ｱﾅﾀﾉ ﾊﾞﾝﾃﾞｽ (");
                    v_str(side_kana(current_is_black));
                    v_str(")｡");
                }
                l_str(" Type a square on the USB keyboard (e.g. d3).");
                v_str(" USB ｷｰﾎﾞｰﾄﾞﾃﾞ ﾏｽｦ ｳﾁｺﾝﾃﾞｸﾀﾞｻｲ (ﾚｲ: d3)");
                uart_print(line);
                uart_print("\n");
                screen_status(VGA_YELLOW);
                int sq = read_move(moves);
                if (sq < 0) {
                    to_pc = 1;          // the game is dropped, not counted
                    break;
                }
                Bitboard newP, newO;
                apply_move(P, O, sq, &newP, &newO);
                black = current_is_black ? newP : newO;
                white = current_is_black ? newO : newP;
                char buf[3];
                square_to_str(sq, buf);
                printf("%s played %s\n", side_name(current_is_black), buf);
                vga_blank(68, 10, 12);
                screen_last_move(current_is_black, sq, 0, 0);
            } else {
                l_clear();
                l_str("AI (");
                l_str(side_name(current_is_black));
                l_str(") is thinking...");
                uart_print(line);
                uart_print("\n");
                v_clear();
                v_str("AI (");
                v_str(side_kana(current_is_black));
                v_str(") ｶﾞ ｶﾝｶﾞｴﾃｲﾏｽ...");
                screen_status(0);
                uint32_t ms;
                SearchResult res = ai_think(black, white, current_is_black, level, &ms);
                if (res.square >= 0) {
                    Bitboard newP, newO;
                    apply_move(P, O, res.square, &newP, &newO);
                    black = current_is_black ? newP : newO;
                    white = current_is_black ? newO : newP;
                    char buf[3];
                    square_to_str(res.square, buf);
                    // "depth 5+": depth 5 finished, and part of depth 6 read
                    printf("AI played %s (depth %d%s, nodes=%d, %d.%d%d%d s)\n", buf,
                           res.depth_reached, res.partial ? "+" : "", (int)res.nodes,
                           (int)(ms / 1000u), (int)(ms / 100u % 10u), (int)(ms / 10u % 10u),
                           (int)(ms % 10u));
                    vga_blank(68, 10, 12);
                    screen_last_move(current_is_black, res.square, &res, ms);
                }
            }

            current_is_black = !current_is_black;
        }
        if (to_pc)
            continue;

        print_board(black, white, 0, black_white);
        update_led_matrix(black, white);
        print_result(black, white);
        if (!two_players)
            screen_stats();             // with this game counted

        // Game over on the screen until a key starts the next menu
        vga_hints(0);
        screen_counts(black, white, 0, 1);
        int bc = popcount(black), wc = popcount(white);
        v_clear();
        v_str("ｼｭｳｷｮｸ: ");
        v_str(side_kana(1));
        v_str(" ");
        v_int(bc);
        v_str(" - ");
        v_int(wc);
        v_str(" ");
        v_str(side_kana(0));
        v_str(bc == wc ? "｡ ﾋｷﾜｹ｡" : "｡ ");
        if (bc != wc) {
            v_str(side_kana(bc > wc));
            v_str("ﾉ ｶﾁ!");
        }
        v_str("  ﾅﾆｶ ｷｰｦ ｵｼﾃｸﾀﾞｻｲ｡");
        screen_status(VGA_YELLOW);
        int from_usb;
        usb_key_flush();
        if (wait_key_press(&from_usb) == 0)
            to_pc = 1;
    }

    return 0;
}
