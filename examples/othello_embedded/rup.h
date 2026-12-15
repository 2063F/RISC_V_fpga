// =============================================================================
// rup.h - Reversi UART Protocol (RUP) draft v0.2, the CPU side
// =============================================================================
// https://github.com/tommie-jp/reversi-uart-protocol (README.ja.md)
//
// The UART receive interrupt (hart 0) takes every byte as it arrives, so
// nothing is lost while the AI is thinking. It splits the bytes into lines
// (CR+LF only, spec 5.2) and
//   - answers PI, VE and CA at once, also in the middle of a search
//     (the PC waits 1 s for +PI),
//   - answers lines that break the rules with -NN (spec 7.3),
//   - drops empty lines and X* lines (no extensions here),
//   - queues SB, SW, MO, PA, BO, EB, EW and ED for the game (rup_poll).
// Whether a queued line fits the state of the game is up to the caller.
// =============================================================================
#ifndef RUP_H
#define RUP_H

#include "othello.h"
#include <stdint.h>

enum {
    RUP_EV_SB = 1,  // you are Black, move first
    RUP_EV_SW,      // you are White, wait for the PC's move
    RUP_EV_MO,      // the PC played sq
    RUP_EV_PA,      // the PC passed
    RUP_EV_BO,      // a board for the next game (rup_bo_board)
    RUP_EV_EB,      // game over: Black won
    RUP_EV_EW,      // game over: White won
    RUP_EV_ED,      // game over: draw
};

typedef struct {
    uint8_t type;   // RUP_EV_*
    int8_t  sq;     // RUP_EV_MO: the square, row * 8 + col
} RupEvent;

// Hart 0 only: installs the trap handler and turns on the UART receive
// interrupt. Call once, early in main.
void rup_init(void);

// Takes the next queued game line; returns 0 if there is none.
int rup_poll(RupEvent *ev);

// For use outside a PC game: 1 if an SB, SW or BO is waiting (it stays
// queued, to start the PC game). Other game lines in front of it are dropped:
// with no PC game on there is nothing for them to act on.
int rup_start_pending(void);

// Sends s followed by CR LF as one line, never mixed with the interrupt's
// answers. s is a protocol line without its line end, e.g. "MOf5", "PA".
void rup_send(const char *s);

// The board of the last BO line.
void rup_bo_board(Bitboard *black, Bitboard *white);

#endif
