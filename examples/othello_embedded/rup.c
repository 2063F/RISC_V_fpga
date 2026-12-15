// =============================================================================
// rup.c - Reversi UART Protocol (RUP) draft v0.2, the CPU side (see rup.h)
// =============================================================================
// The UART receiver (uart_rx.v) holds one byte, so the bytes are taken by the
// receive interrupt and split into lines here. Everything that sends runs
// with interrupts off on hart 0 - the interrupt itself, and rup_send - so the
// answers of the interrupt never land in the middle of another line. While
// it waits for the transmitter, it keeps taking received bytes, so none is
// lost while a long line goes out.
// =============================================================================
#include "rup.h"
#include "uart.h"
#include "csr.h"
#include "mp.h"

// Kept up to date by uart_putchar (uart.h): where main's own output (the
// menu, the board) stands. If the interrupt comes in the middle of a line, it
// ends that line first, so that +PI arrives as a line of its own: after the
// interrupt, main's text goes on as a line of its own too.
volatile unsigned char uart_line_open;

// Name in the answer to VE: +VE02<name>, at most 16 printable characters
#define RUP_VERSION_LINE "+VE02RV32-Tang25K"
// Every line this side takes, for CA (spec 7.2 #11)
#define RUP_CA_LINE "+CA SB SW MO PA BO EB EW ED PI VE CA"

// Longest line kept: BO and its 64 squares. Longer lines are only counted.
#define LINE_MAX 66

// -----------------------------------------------------------------------------
// Answers: queued by the line parser, sent by flush_answers
// -----------------------------------------------------------------------------
#define ANS_SIZE 8
static const char *ans_q[ANS_SIZE];
static uint8_t ans_head, ans_tail;      // touched only with interrupts off

static const char *const err_line[8] = {
    "-00", "-01", "-02", "-03", "-04", "-05", "-06", "-07",
};

static void answer(const char *s)
{
    uint8_t next = (uint8_t)((ans_head + 1u) % ANS_SIZE);
    if (next != ans_tail) {             // full: the PC gets no answer and asks again
        ans_q[ans_head] = s;
        ans_head = next;
    }
}

// -----------------------------------------------------------------------------
// Game lines for rup_poll: written by the interrupt, read by main
// -----------------------------------------------------------------------------
#define EVQ_SIZE 16
static volatile RupEvent evq[EVQ_SIZE];
static volatile uint8_t evq_head, evq_tail;

// volatile: also keeps GCC from turning the copy into a memcpy call (no libc)
static volatile char bo_squares[64];    // the 64 squares of the last BO line

static void queue_event(uint8_t type, int sq)
{
    uint8_t next = (uint8_t)((evq_head + 1u) % EVQ_SIZE);
    if (next == evq_tail) {
        answer(err_line[0]);            // nobody is reading: report it, drop the line
        return;
    }
    evq[evq_head].type = type;
    evq[evq_head].sq   = (int8_t)sq;
    evq_head = next;
}

// -----------------------------------------------------------------------------
// One complete line (without CR LF)
// -----------------------------------------------------------------------------
static char    line[LINE_MAX];
static uint8_t line_len;                // bytes received, may pass LINE_MAX
static uint8_t after_cr;                // the last byte was CR
static uint8_t skipping;                // after an error: drop bytes up to LF

static int is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static int is_lower(char c) { return c >= 'a' && c <= 'z'; }

#define CMD(a, b) (((unsigned)(a) << 8) | (unsigned)(b))

static void line_done(void)
{
    unsigned n = line_len;
    if (n == 0)
        return;                         // empty line: dropped without a word (5.1)
    if (line[0] == 'X')
        return;                         // X*: no extensions here, dropped (5, 11)
    if (n > LINE_MAX) {
        answer(err_line[0]);
        return;
    }
    char c0 = line[0];
    char c1 = n >= 2 ? line[1] : '\0';
    if (!is_upper(c0) || !is_upper(c1)) {
        // "pi", "Pi": lowercase command (02); anything else is unknown (01)
        int letters = (is_upper(c0) || is_lower(c0)) && (is_upper(c1) || is_lower(c1));
        answer(err_line[letters ? 2 : 1]);
        return;
    }

    switch (CMD(c0, c1)) {
    case CMD('P', 'I'):
        answer(n == 2 ? "+PI" : err_line[0]);
        return;
    case CMD('V', 'E'):
        answer(n == 2 ? RUP_VERSION_LINE : err_line[0]);
        return;
    case CMD('C', 'A'):
        answer(n == 2 ? RUP_CA_LINE : err_line[0]);
        return;
    case CMD('M', 'O'):
        // Column a-h and row 1-8, lowercase only (8)
        if (n != 4 || line[2] < 'a' || line[2] > 'h' || line[3] < '1' || line[3] > '8') {
            answer(err_line[4]);
            return;
        }
        queue_event(RUP_EV_MO, (line[3] - '1') * 8 + (line[2] - 'a'));
        return;
    case CMD('B', 'O'):
        if (n != 66) {
            answer(err_line[0]);
            return;
        }
        for (int i = 0; i < 64; i++) {
            if (line[2 + i] < '0' || line[2 + i] > '2') {
                answer(err_line[0]);
                return;
            }
        }
        for (int i = 0; i < 64; i++)
            bo_squares[i] = line[2 + i];
        queue_event(RUP_EV_BO, 0);
        return;
    default:
        break;
    }

    // The game lines without arguments
    uint8_t type;
    switch (CMD(c0, c1)) {
    case CMD('S', 'B'): type = RUP_EV_SB; break;
    case CMD('S', 'W'): type = RUP_EV_SW; break;
    case CMD('P', 'A'): type = RUP_EV_PA; break;
    case CMD('E', 'B'): type = RUP_EV_EB; break;
    case CMD('E', 'W'): type = RUP_EV_EW; break;
    case CMD('E', 'D'): type = RUP_EV_ED; break;
    default:
        answer(err_line[1]);            // unknown command
        return;
    }
    if (n != 2) {
        answer(err_line[0]);
        return;
    }
    queue_event(type, 0);
}

// One received byte. Lines end with CR LF and nothing else (spec 5.2): a CR
// not followed by LF, or an LF without the CR before it, is answered with
// -03 once and the rest up to the next LF is dropped.
static void rx_byte(uint8_t b)
{
    if (skipping) {
        if (b == '\n') {
            skipping = 0;
            line_len = 0;
        }
        return;
    }
    if (after_cr) {
        after_cr = 0;
        if (b == '\n') {
            line_done();
        } else {
            answer(err_line[3]);
            skipping = 1;
        }
        line_len = 0;
        return;
    }
    if (b == '\r') {
        after_cr = 1;
        return;
    }
    if (b == '\n') {                    // this LF ends the bad line itself
        answer(err_line[3]);
        line_len = 0;
        return;
    }
    if (b < 0x20u || b > 0x7Eu) {       // tab, DEL, other controls, 0x80 and up
        answer(err_line[7]);
        skipping = 1;
        return;
    }
    if (line_len < LINE_MAX)
        line[line_len] = (char)b;
    if (line_len < 255u)
        line_len++;
}

// Takes a received byte if one is waiting; returns 1 if it did.
static int rx_service(void)
{
    if ((*UART_RX_STAT & 1) == 0)
        return 0;
    rx_byte((uint8_t)*UART_RX_DATA);
    return 1;
}

// -----------------------------------------------------------------------------
// Sending (interrupts off)
// -----------------------------------------------------------------------------
static void tx_byte(char c)
{
    while (*UART_TX_STAT & 1)
        rx_service();
    *UART_TX_DATA = c;
}

static void tx_line(const char *s)
{
    while (*s)
        tx_byte(*s++);
    tx_byte('\r');
    tx_byte('\n');
}

// Sends the queued answers, also those to lines that arrive meanwhile.
// Returns 1 if it sent any.
static int flush_answers(void)
{
    int sent = 0;
    while (ans_tail != ans_head) {
        const char *s = ans_q[ans_tail];
        ans_tail = (uint8_t)((ans_tail + 1u) % ANS_SIZE);
        tx_line(s);
        sent = 1;
    }
    return sent;
}

// -----------------------------------------------------------------------------
// The trap handler of hart 0
// -----------------------------------------------------------------------------
// aligned(4): mtvec keeps only bits 31:2 of the address, and with compressed
// instructions GCC may put a function on a 2-byte boundary.
static void __attribute__((interrupt("machine"), aligned(4))) rup_trap(void)
{
    unsigned int cause = read_csr(mcause);
    if ((cause & MCAUSE_INTERRUPT) == 0u) {
        // An exception. With no handler (mtvec = 0) it used to start the
        // program again from _start; keep it that way. Hart 1 goes back to
        // reset first: _start clears .bss, the search state hart 1 works on,
        // and main starts it again from the beginning (hart_start).
        hart_stop(1);
        __asm__ volatile ("j _start");
    }
    if (MCAUSE_CODE(cause) == IRQ_M_EXT) {
        while (rx_service()) {
        }
        unsigned char open = uart_line_open;
        if (ans_tail != ans_head && open) {
            // 1: in the middle of a line - end it. 2: its CR is out - send the
            // LF here, and a CR after the answers for main's own LF, which
            // then ends an empty line (dropped by the PC, spec 5.1).
            if (open == 1)
                tx_byte('\r');
            tx_byte('\n');
        }
        if (flush_answers()) {
            if (open == 2)
                tx_byte('\r');
            uart_line_open = open == 2 ? 2 : 0;
            // main's own UART output (the menu, the board) may have checked
            // that the transmitter was free just before this interrupt: let
            // the last byte go out before handing the transmitter back.
            while (*UART_TX_STAT & 1)
                rx_service();
        }
    }
}

void rup_init(void)
{
    // A byte left over from before a reset would start with half a line
    while (*UART_RX_STAT & 1)
        (void)*UART_RX_DATA;
    write_csr(mtvec, (unsigned int)rup_trap);
    set_csr(mie, MIE_MEIE);
    set_csr(mstatus, MSTATUS_MIE);
}

int rup_poll(RupEvent *ev)
{
    uint8_t t = evq_tail;
    if (t == evq_head)
        return 0;
    ev->type = evq[t].type;
    ev->sq   = evq[t].sq;
    evq_tail = (uint8_t)((t + 1u) % EVQ_SIZE);
    return 1;
}

int rup_start_pending(void)
{
    for (;;) {
        uint8_t t = evq_tail;
        if (t == evq_head)
            return 0;
        uint8_t type = evq[t].type;
        if (type == RUP_EV_SB || type == RUP_EV_SW || type == RUP_EV_BO)
            return 1;
        evq_tail = (uint8_t)((t + 1u) % EVQ_SIZE);
    }
}

// Clears mstatus.MIE and returns the old mstatus
static inline unsigned int irq_off(void)
{
    unsigned int old;
    __asm__ volatile ("csrrc %0, mstatus, %1" : "=r"(old) : "r"(MSTATUS_MIE) : "memory");
    return old;
}

static inline void irq_restore(unsigned int old)
{
    if (old & MSTATUS_MIE)
        set_csr(mstatus, MSTATUS_MIE);
}

void rup_send(const char *s)
{
    unsigned int m = irq_off();
    tx_line(s);
    flush_answers();                    // answers to lines that came in meanwhile
    irq_restore(m);
}

void rup_bo_board(Bitboard *black, Bitboard *white)
{
    unsigned int m = irq_off();
    Bitboard b = 0, w = 0;
    for (int i = 0; i < 64; i++) {      // a1, b1, ... h1, a2, ... h8 = sq 0..63
        if (bo_squares[i] == '1')
            b |= 1ULL << i;
        else if (bo_squares[i] == '2')
            w |= 1ULL << i;
    }
    irq_restore(m);
    *black = b;
    *white = w;
}
