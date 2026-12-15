`timescale 1ns / 1ps
// =============================================================================
// tb_othello_rup.v - The Othello program as a RUP v0.2 CPU (PC mode)
// =============================================================================
// Runs examples/othello_embedded/othello.hex on fpga_top, plays the PC over
// uart_rx and checks every line that comes back on uart_tx:
//
//   1. at the menu: PI / VE / CA, three queries back to back, the errors of
//      spec 5.1 / 5.2 (-01 -02 -03 -04 -07), empty and X* lines (no answer)
//   2. matrix key 12 twice: the AI plays the PC at level 1 (fast in sim);
//      PIs while the menu is printed again are answered as lines of their
//      own, not in the middle of a menu line (uart_line_open)
//   3. SB from the menu: PC mode, the AI's first move is d3, c4, f5 or e6;
//      an illegal MO gets RS, EB ends the game, MO with no game gets -06
//   4. BO + SW + MO: the AI's only legal answer (c6)
//   5. BO + SW + PA: the AI moves after the PC's pass (c1)
//   6. BO + SB: the AI has no move and passes; once neither side can move
//      it sends nothing more
//   7. SB during a game starts a new one; a BO during a game is the board
//      of the next SB / SW, unless another game line comes first
//   8. RS: an illegal MO gets RS; the BO that follows replaces the board,
//      whether it is the board before the MO or after it; after three RSs
//      in a row an illegal MO gets -05
//   9. level 4 (2 harts, depth 2): PI while the AI is thinking is answered
//      before its move
//  10. at the menu a lone MO is dropped without a word; then a game against
//      the AI at level 1 from the matrix keyboard, and SB in the middle of it
//      switches to PC mode at once
//
// In PC mode the UART must carry protocol lines only: each step takes the
// next line and compares it whole, so any other output fails the test.
// =============================================================================

module tb_othello_rup;

    parameter CLK_PERIOD  = 20;    // 50 MHz
    parameter BIT_NS      = 1_000_000_000 / 115200;
    parameter BIT_HALF_NS = BIT_NS / 2;

    reg        clk = 0;
    reg        rst_btn = 1;
    wire [1:0] led;
    wire       uart_tx_pin;
    reg        uart_rx_pin = 1'b1;
    wire [7:0] kbd_row;
    reg  [6:0] key = 0;            // pressed matrix key 1-64, 0 = none

    always #(CLK_PERIOD/2) clk = ~clk;

    wire [2:0] key_row = (key - 7'd1) >> 3;
    wire [2:0] key_col = (key - 7'd1);
    wire [7:0] kbd_col = (key != 0 && !kbd_row[key_row]) ? ~(8'd1 << key_col) : 8'hFF;

    fpga_top #(
        .INIT_FILE("examples/othello_embedded/othello.hex")
    ) uut (
        .clk      (clk),
        .rst_btn  (rst_btn),
        .user_btn (1'b0),
        .led      (led),
        .uart_tx  (uart_tx_pin),
        .uart_rx  (uart_rx_pin),
        .kbd_row  (kbd_row),
        .kbd_col  (kbd_col)
    );

    // -------------------------------------------------------------------------
    // UART capture: complete lines into a queue. A line must end in CR LF.
    // -------------------------------------------------------------------------
    localparam LW = 8 * 80;
    reg [LW-1:0] lines [0:255];
    integer      lines_w = 0, lines_r = 0;
    reg [LW-1:0] cur = 0;
    reg          last_cr = 0;
    reg [7:0]    data;
    event        got_line;
    integer      i;
    integer      bad_ending = 0;

    initial begin
        forever begin
            @(negedge uart_tx_pin);
            #(BIT_HALF_NS);
            for (i = 0; i < 8; i = i + 1) begin
                #(BIT_NS);
                data[i] = uart_tx_pin;
            end
            #(BIT_NS + BIT_HALF_NS);
            if (data == 8'h0A) begin
                if (!last_cr)
                    bad_ending = bad_ending + 1;
                lines[lines_w[7:0]] = cur;
                lines_w = lines_w + 1;
                cur = 0;
                -> got_line;
            end else if (data != 8'h0D) begin
                if (last_cr)
                    bad_ending = bad_ending + 1;
                cur = {cur[LW-9:0], data};
            end
            last_cr = (data == 8'h0D);
        end
    end

    integer step = 0;

    task fail(input [8*64-1:0] why);
        begin
            $display("\nFAIL at step %0d: %0s", step, why);
            $finish;
        end
    endtask

    reg [LW-1:0] got;

    task next_line;
        begin
            while (lines_r >= lines_w)
                @(got_line);
            got = lines[lines_r[7:0]];
            lines_r = lines_r + 1;
        end
    endtask

    // The next line must be s
    task expect(input [LW-1:0] s);
        begin
            next_line;
            if (got !== s) begin
                $display("\nexpected \"%0s\", got \"%0s\"", s, got);
                fail("unexpected line");
            end
            $display("  > %0s", got);
        end
    endtask

    // Skips lines up to and including s (the menu text before PC mode)
    task skip_until(input [LW-1:0] s);
        begin
            next_line;
            while (got !== s)
                next_line;
        end
    endtask

    // Like skip_until, counting the +PI lines on the way
    integer pi_seen;
    task skip_until_pi(input [LW-1:0] s);
        begin
            next_line;
            while (got !== s) begin
                if (got === "+PI") begin
                    pi_seen = pi_seen + 1;
                    $display("  > +PI (between the menu lines)");
                end
                next_line;
            end
        end
    endtask

    // No line may arrive within ms milliseconds
    task expect_silence(input integer ms);
        begin
            #(ms * 1_000_000);
            if (lines_r != lines_w) begin
                next_line;
                $display("\nunexpected \"%0s\"", got);
                fail("a line where none was due");
            end
        end
    endtask

    // -------------------------------------------------------------------------
    // UART send (PC -> CPU), 8N1, no gap between bytes
    // -------------------------------------------------------------------------
    task send_byte(input [7:0] b);
        integer k;
        begin
            uart_rx_pin = 1'b0;
            #(BIT_NS);
            for (k = 0; k < 8; k = k + 1) begin
                uart_rx_pin = b[k];
                #(BIT_NS);
            end
            uart_rx_pin = 1'b1;
            #(BIT_NS);
        end
    endtask

    // The n characters of s (right-aligned, like a string literal)
    task send_raw(input [LW-1:0] s, input integer n);
        integer k;
        begin
            for (k = n - 1; k >= 0; k = k - 1)
                send_byte(s[8*k +: 8]);
        end
    endtask

    task crlf;
        begin
            send_byte(8'h0D);
            send_byte(8'h0A);
        end
    endtask

    // A protocol line: s and CR LF
    task send(input [LW-1:0] s, input integer n);
        begin
            $display("  < %0s", s);
            send_raw(s, n);
            crlf;
        end
    endtask

    // -------------------------------------------------------------------------
    // Matrix key presses (as in tb_othello_menu.v)
    // -------------------------------------------------------------------------
    reg [6:0] press_key = 0;
    event     do_press;

    initial forever begin
        @(do_press);
        key = press_key;
        #4_000_000;
        key = 0;
    end

    task press(input [6:0] k);
        begin
            #1_000_000;
            press_key = k;
            -> do_press;
        end
    endtask

    // A test position: White a1, Black b1. Black has no move, White only c1.
    localparam [8*66-1:0] BO_CORNER =
        "BO2100000000000000000000000000000000000000000000000000000000000000";
    // Black to move: after d3, White's only move is c6.
    localparam [8*66-1:0] BO_FORCED =
        "BO0000000000000000000002000002200000021100000100000010000000000000";
    // BO_FORCED after Black's d3 (White to move, only c6)
    localparam [8*66-1:0] BO_AFTER_D3 =
        "BO0000000000000000000102000001100000011100000100000010000000000000";
    localparam [LW-1:0] MENU_END =
        "Keys 1-12 on the matrix, F1-F12 or 1-9 and 0 on a USB keyboard.";

    reg [15:0] sq;

    initial begin
        $display("=== Othello RUP (PC mode) testbench ===");
        repeat (5) @(posedge clk);
        rst_btn = 0;

        // ---------------------------------------------------------------
        step = 1;
        $display("[1] queries and errors at the menu");
        skip_until(MENU_END);
        send("PI", 2);  expect("+PI");
        send("VE", 2);  expect("+VE02RV32-Tang25K");
        send("CA", 2);  expect("+CA SB SW MO PA BO EB EW ED PI VE CA");
        // back to back: the answers go out while the next line comes in
        $display("  < VE PI CA (back to back)");
        send_raw("VE", 2); crlf; send_raw("PI", 2); crlf; send_raw("CA", 2); crlf;
        expect("+VE02RV32-Tang25K");
        expect("+PI");
        expect("+CA SB SW MO PA BO EB EW ED PI VE CA");
        $display("  < PI LF");
        send_raw("PI", 2); send_byte(8'h0A);                 expect("-03");
        send("pi", 2);                                       expect("-02");
        send("Pi", 2);                                       expect("-02");
        $display("  < PI CR CR LF");
        send_raw("PI", 2); send_byte(8'h0D); crlf;           expect("-03");
        $display("  < PI CR VE CR LF (VE is dropped with the bad line)");
        send_raw("PI", 2); send_byte(8'h0D); send("VE", 2);  expect("-03");
        send("MOD3", 4);                                     expect("-04");
        send("MOz9", 4);                                     expect("-04");
        send("AA", 2);                                       expect("-01");
        $display("  < P TAB I");
        send_raw("P", 1); send_byte(8'h09); send("I", 1);    expect("-07");
        $display("  < (empty line), XB");
        crlf;
        send("XB", 2);
        send("PI", 2);  expect("+PI");      // nothing came for the two lines above

        // ---------------------------------------------------------------
        step = 2;
        $display("[2] key 12 twice: level 1 against the PC");
        pi_seen = 0;
        press(12);
        // The menu takes some 60 ms to print again: three PIs in the middle
        // of it. A +PI inside a menu line would never match, and the menu
        // line it split would not either.
        #5_000_000;  send("PI", 2);
        #7_000_000;  send("PI", 2);
        #7_000_000;  send("PI", 2);
        skip_until_pi(" 12  Level against the PC: 6 Expert, 1 hart");
        skip_until_pi(MENU_END);
        while (pi_seen < 3) begin
            next_line;
            if (got === "+PI") pi_seen = pi_seen + 1;
            else if (got !== 0) fail("+PI expected after the menu");
        end
        press(12);
        skip_until(" 12  Level against the PC: 1 Settai (for kids)");
        skip_until(MENU_END);
        #2_000_000;

        // ---------------------------------------------------------------
        step = 3;
        $display("[3] SB from the menu");
        send("SB", 2);
        next_line;
        $display("  > %0s", got);
        sq = got[15:0];
        if (got[LW-1:32] !== 0 || got[31:16] !== "MO" ||
            (sq !== "d3" && sq !== "c4" && sq !== "f5" && sq !== "e6"))
            fail("first move of Black");
        send("MOa1", 4);  expect("RS");     // not a legal move for White
        send("EB", 2);
        send("MOd3", 4);  expect("-06");    // no game on
        send("PA", 2);    expect("-06");

        // ---------------------------------------------------------------
        step = 4;
        $display("[4] BO, SW, MO: the only answer");
        send(BO_FORCED, 66);
        send("SW", 2);
        send("MOd3", 4);  expect("MOc6");
        send("PI", 2);    expect("+PI");
        send("ED", 2);

        // ---------------------------------------------------------------
        step = 5;
        $display("[5] BO, SW, PA: the AI moves after the PC passes");
        send(BO_CORNER, 66);
        send("SW", 2);
        send("PA", 2);    expect("MOc1");
        send("EW", 2);

        // ---------------------------------------------------------------
        step = 6;
        $display("[6] BO, SB: the AI has no move");
        send(BO_CORNER, 66);
        send("SB", 2);    expect("PA");
        send("MOc1", 4);  // all White now: no PA after the end of the game
        send("EW", 2);
        send("PI", 2);    expect("+PI");

        // ---------------------------------------------------------------
        step = 7;
        $display("[7] BO during a game, SB during a game");
        send("SB", 2);
        next_line;  $display("  > %0s", got);
        if (got[31:16] !== "MO") fail("SB from the start position");
        send(BO_CORNER, 66);  // no answer: the board of the next SB / SW
        send("SB", 2);        // a new game from that board: no move for Black
        expect("PA");
        send("ED", 2);
        send("SW", 2);        // from the start position
        send(BO_CORNER, 66);
        send("MOd3", 4);      // drops the BO: a move on the real board
        next_line;  $display("  > %0s", got);
        if (got[31:16] !== "MO") fail("answer to d3");
        send("ED", 2);
        send("SB", 2);        // the start position again, not the dropped BO
        next_line;  $display("  > %0s", got);
        sq = got[15:0];
        if (got[31:16] !== "MO" ||
            (sq !== "d3" && sq !== "c4" && sq !== "f5" && sq !== "e6"))
            fail("first move of the new game");
        send("ED", 2);
        expect_silence(5);

        // ---------------------------------------------------------------
        step = 8;
        $display("[8] RS: the boards apart");
        // BO before the move, then the move again (the spec's example)
        send(BO_FORCED, 66);
        send("SW", 2);
        send("MOa1", 4);      expect("RS");
        send(BO_FORCED, 66);
        send("MOd3", 4);      expect("MOc6");
        send("ED", 2);
        // BO with the move already on it (what tommieChat sends)
        send(BO_FORCED, 66);
        send("SW", 2);
        send("MOa1", 4);      expect("RS");
        send(BO_AFTER_D3, 66);
        send("MOd3", 4);      expect("MOc6");
        send("ED", 2);
        // three RSs, then -05; a legal move still works after that
        send(BO_FORCED, 66);
        send("SW", 2);
        send("MOa1", 4);      expect("RS");
        send("MOa1", 4);      expect("RS");
        send("MOa1", 4);      expect("RS");
        send("MOa1", 4);      expect("-05");
        send("MOd3", 4);      expect("MOc6");
        send("ED", 2);

        // ---------------------------------------------------------------
        step = 9;
        $display("[9] PI while the AI is thinking (level 4, 2 harts)");
        // Back to the menu with a key, then key 12 three times: 1 -> 4
        press(1);
        skip_until(MENU_END);
        press(12);  skip_until(MENU_END);
        press(12);  skip_until(MENU_END);
        press(12);
        skip_until(" 12  Level against the PC: 4 Hard");
        skip_until(MENU_END);
        #2_000_000;
        send("SB", 2);
        send("PI", 2);
        expect("+PI");          // before the move: the AI is still reading
        next_line;  $display("  > %0s", got);
        if (got[31:16] !== "MO") fail("move at level 4");
        send("ED", 2);
        send("PI", 2);  expect("+PI");

        // ---------------------------------------------------------------
        step = 10;
        $display("[10] SB during a game against a person");
        press(1);                       // PC mode -> menu
        skip_until(MENU_END);
        send("MOd3", 4);                // no PC game: dropped, no PC mode
        send("PI", 2);  expect("+PI");
        press(1);                       // vs AI, level 1, you move first (Red)
        skip_until("Your move (Red). Press a key (1-64) or type a square (e.g. d3).");
        #2_000_000;
        send("SB", 2);
        next_line;  $display("  > %0s", got);
        sq = got[15:0];
        if (got[LW-1:32] !== 0 || got[31:16] !== "MO" ||
            (sq !== "d3" && sq !== "c4" && sq !== "f5" && sq !== "e6"))
            fail("first move after SB during a game");
        send("ED", 2);
        send("PI", 2);  expect("+PI");

        if (bad_ending != 0)
            fail("a line did not end in CR LF");
        #1_000_000;
        $display("\nALL TESTS PASSED!");
        $finish;
    end

    initial begin
        #6_000_000_000;     // 6 s
        $display("\nFAIL: timed out at step %0d", step);
        $finish;
    end

endmodule
