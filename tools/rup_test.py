#!/usr/bin/env python3
"""rup_test.py - Plays a RUP v0.2 CPU over a serial port and checks it.

Reversi UART Protocol (RUP) draft v0.2:
https://github.com/tommie-jp/reversi-uart-protocol

The board must be in PC mode or at the menu (examples/othello_embedded: menu
key 11, or the menu simply showing - SB / SW from here starts PC mode).

  1. PI / VE / CA and a few lines that break the rules (expects -NN)
  2. games: this script plays random legal moves, alternating SB and SW,
     checks every move and pass of the CPU against its own board, and sends
     PI every --ping seconds while the CPU thinks (the answer must come
     within 1 s); at the end EB / EW / ED as the spec says the PC does

Needs pyserial (pip install pyserial).

  python tools/rup_test.py COM5
  python tools/rup_test.py /dev/ttyUSB1 --games 3 --seed 1
"""
import argparse
import random
import sys
import time

import serial

DIRS = [(-1, -1), (-1, 0), (-1, 1), (0, -1), (0, 1), (1, -1), (1, 0), (1, 1)]
EMPTY, BLACK, WHITE = 0, 1, 2


def flips(board, sq, me):
    if board[sq] != EMPTY:
        return []
    r, c = divmod(sq, 8)
    out = []
    for dr, dc in DIRS:
        rr, cc, run = r + dr, c + dc, []
        while 0 <= rr < 8 and 0 <= cc < 8 and board[rr * 8 + cc] == 3 - me:
            run.append(rr * 8 + cc)
            rr, cc = rr + dr, cc + dc
        if run and 0 <= rr < 8 and 0 <= cc < 8 and board[rr * 8 + cc] == me:
            out += run
    return out


def legal_moves(board, me):
    return [sq for sq in range(64) if flips(board, sq, me)]


def play(board, sq, me):
    for f in flips(board, sq, me):
        board[f] = me
    board[sq] = me


def sq_name(sq):
    return "abcdefgh"[sq % 8] + str(sq // 8 + 1)


def sq_parse(s):
    return (ord(s[1]) - ord("1")) * 8 + (ord(s[0]) - ord("a"))


class Link:
    def __init__(self, port, baud, verbose):
        self.ser = serial.Serial(port, baud, timeout=0.05)
        self.buf = b""
        self.verbose = verbose

    def send_raw(self, data):
        self.ser.write(data)
        self.ser.flush()

    def send(self, line):
        if self.verbose:
            print("  <", line)
        self.send_raw(line.encode("ascii") + b"\r\n")

    def recv(self, timeout):
        """The next line (without CR LF), or None after timeout seconds."""
        end = time.monotonic() + timeout
        while True:
            i = self.buf.find(b"\n")
            if i >= 0:
                raw, self.buf = self.buf[: i + 1], self.buf[i + 1:]
                if not raw.endswith(b"\r\n") or b"\r" in raw[:-2]:
                    raise AssertionError(f"line not ending in CR LF: {raw!r}")
                line = raw[:-2].decode("ascii", "replace")
                if self.verbose:
                    print("  >", line)
                return line
            if time.monotonic() >= end:
                return None
            self.buf += self.ser.read(256)

    def drain(self, quiet=0.3):
        """Drops whatever comes until the line has been quiet for a while."""
        while self.ser.read(256):
            time.sleep(quiet)
        self.buf = b""

    def expect(self, want, timeout=1.0):
        got = self.recv(timeout)
        if got is None or not got.startswith(want):
            raise AssertionError(f"expected {want!r}, got {got!r}")
        return got


def check_basics(link):
    print("[basics]")
    link.send("PI")
    link.expect("+PI")
    link.send("VE")
    ve = link.expect("+VE")
    if len(ve) < 5 or not ve[3:5].isdigit():
        raise AssertionError(f"bad VE answer {ve!r}")
    link.send("CA")
    ca = link.expect("+CA ").split()[1:]
    for cmd in ("SB", "SW", "MO", "PA", "EB", "EW", "ED", "PI", "VE", "CA"):
        if cmd not in ca:
            raise AssertionError(f"CA does not list {cmd}: {ca}")
    for raw, what in ((b"PI\n", "LF only"), (b"pi\r\n", "lowercase"),
                      (b"PI\r\r\n", "CR CR LF"), (b"MOz9\r\n", "bad square"),
                      (b"AA\r\n", "unknown command")):
        if link.verbose:
            print("  <", raw, f"({what})")
        link.send_raw(raw)
        link.expect("-")
    link.send_raw(b"\r\n")              # empty line: no answer
    link.send("PI")
    link.expect("+PI")
    print("  ok:", ve)


def play_game(link, cpu_black, rng, ping_every, move_timeout, stats):
    board = [EMPTY] * 64
    board[27] = board[36] = WHITE
    board[28] = board[35] = BLACK
    cpu = BLACK if cpu_black else WHITE
    pc = 3 - cpu
    link.send("SB" if cpu_black else "SW")
    to_move = BLACK
    record = []

    while True:
        cpu_moves = legal_moves(board, cpu)
        pc_moves = legal_moves(board, pc)
        if not cpu_moves and not pc_moves:
            break
        if to_move == cpu:
            # Wait for the CPU's move, pinging it while it thinks
            t0 = time.monotonic()
            next_ping = t0 + ping_every
            ping_sent = None
            while True:
                if time.monotonic() - t0 > move_timeout:
                    raise AssertionError("no move within the move timeout")
                if ping_sent is None and time.monotonic() >= next_ping:
                    link.send("PI")
                    ping_sent = time.monotonic()
                line = link.recv(0.05)
                if line is None:
                    if ping_sent is not None and time.monotonic() - ping_sent > 1.0:
                        raise AssertionError("no +PI within 1 s while thinking")
                    continue
                if line == "+PI" and ping_sent is not None:
                    stats["ping_max"] = max(stats["ping_max"], time.monotonic() - ping_sent)
                    stats["pings"] += 1
                    ping_sent = None
                    next_ping = time.monotonic() + ping_every
                    continue
                break
            stats["think_max"] = max(stats["think_max"], time.monotonic() - t0)
            if line == "PA":
                if cpu_moves:
                    raise AssertionError(f"CPU passed with legal moves {list(map(sq_name, cpu_moves))}")
                record.append("--")
            elif len(line) == 4 and line.startswith("MO"):
                sq = sq_parse(line[2:])
                if sq not in cpu_moves:
                    raise AssertionError(f"CPU played illegal {line}")
                play(board, sq, cpu)
                record.append(line[2:])
            else:
                raise AssertionError(f"unexpected line {line!r} on the CPU's turn")
            if ping_sent is not None:   # the ping that crossed the move
                link.expect("+PI")
        else:
            if pc_moves:
                sq = rng.choice(pc_moves)
                play(board, sq, pc)
                link.send("MO" + sq_name(sq))
                record.append(sq_name(sq))
            else:
                link.send("PA")
                record.append("--")
        to_move = 3 - to_move

    b, w = board.count(BLACK), board.count(WHITE)
    # Neither side can move. The PC calls the end; the CPU should not answer
    # the last move with a PA (it is not its turn to pass, the game is over).
    late = link.recv(0.3)
    if late is not None:
        raise AssertionError(f"{late!r} after the end of the game")
    link.send("EB" if b > w else "EW" if w > b else "ED")
    mine = b if cpu_black else w
    theirs = w if cpu_black else b
    result = "win" if mine > theirs else "loss" if mine < theirs else "draw"
    stats[result] += 1
    print(f"  CPU {'Black' if cpu_black else 'White'}: {b}-{w}, CPU {result}"
          f"  ({' '.join(record)})")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--games", type=int, default=2)
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--ping", type=float, default=0.5,
                    help="seconds between PIs while the CPU thinks")
    ap.add_argument("--move-timeout", type=float, default=60.0)
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    link = Link(args.port, args.baud, args.verbose)
    link.drain()
    rng = random.Random(args.seed)
    stats = {"win": 0, "loss": 0, "draw": 0, "pings": 0, "ping_max": 0.0, "think_max": 0.0}
    try:
        check_basics(link)
        print("[games]")
        for g in range(args.games):
            play_game(link, g % 2 == 0, rng, args.ping, args.move_timeout, stats)
    except AssertionError as e:
        print("FAIL:", e)
        return 1
    print(f"OK: CPU {stats['win']} wins, {stats['loss']} losses, {stats['draw']} draws;"
          f" {stats['pings']} PIs while thinking, slowest +PI {stats['ping_max'] * 1000:.0f} ms;"
          f" longest move {stats['think_max']:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
