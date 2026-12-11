`timescale 1ns / 1ps
// =============================================================================
// tb_tmds_encoder.v - Testbench for tmds_encoder.v
// =============================================================================
// Checks, on every symbol two clocks after its input:
//   - active video: decoding the symbol gives back the pixel component
//     (the decoder below is written from the spec, independently of the
//     encoder's choices);
//   - blanking: the control token for {c1, c0};
//   - DC balance: the running disparity of the bits actually sent (ones minus
//     zeros since the last blanking period) never leaves +-MAX_DISP.
// Stimulus: all 256 values in order (several passes, so each value meets
// many disparities), long runs of one value (the worst case for balance),
// then random pixels with random blanking periods and control bits.
// =============================================================================

module tb_tmds_encoder;

    localparam integer MAX_DISP = 16;

    reg        clk = 0;
    reg        rst_n = 0;
    reg  [7:0] d = 0;
    reg        de = 0;
    reg        c0 = 0, c1 = 0;
    wire [9:0] q;

    always #20 clk = ~clk;   // 25 MHz

    tmds_encoder dut (
        .clk   (clk),
        .rst_n (rst_n),
        .d     (d),
        .de    (de),
        .c0    (c0),
        .c1    (c1),
        .q_out (q)
    );

    // Inputs delayed by the encoder's two-clock latency
    reg [7:0] d1, d2;
    reg       de1, de2, c01, c02, c11, c12, v1, v2;
    always @(posedge clk) begin
        d1 <= d;   d2 <= d1;
        de1 <= de; de2 <= de1;
        c01 <= c0; c02 <= c01;
        c11 <= c1; c12 <= c11;
        v1 <= rst_n; v2 <= v1;
    end

    function [7:0] tmds_decode;
        input [9:0] s;
        reg   [7:0] m;
        integer k;
        begin
            m = s[9] ? ~s[7:0] : s[7:0];
            tmds_decode[0] = m[0];
            for (k = 1; k < 8; k = k + 1)
                tmds_decode[k] = s[8] ? (m[k] ^ m[k-1]) : ~(m[k] ^ m[k-1]);
        end
    endfunction

    function [9:0] token;
        input [1:0] c;   // {c1, c0}
        begin
            case (c)
                2'b00:   token = 10'b1101010100;
                2'b01:   token = 10'b0010101011;
                2'b10:   token = 10'b0101010100;
                default: token = 10'b1010101011;
            endcase
        end
    endfunction

    function integer disp10;   // ones minus zeros of a symbol
        input [9:0] s;
        integer k;
        begin
            disp10 = 0;
            for (k = 0; k < 10; k = k + 1)
                disp10 = disp10 + (s[k] ? 1 : -1);
        end
    endfunction

    integer errors = 0, checked = 0, tokens = 0;
    integer disp = 0, max_disp = 0;

    always @(negedge clk) begin
        if (v2) begin
            if (de2) begin
                checked = checked + 1;
                if (tmds_decode(q) !== d2) begin
                    errors = errors + 1;
                    if (errors <= 10)
                        $display("FAIL: d=%02h encoded %b decodes to %02h", d2, q, tmds_decode(q));
                end
                disp = disp + disp10(q);
                if (disp > max_disp)  max_disp = disp;
                if (-disp > max_disp) max_disp = -disp;
                if (disp > MAX_DISP || disp < -MAX_DISP) begin
                    errors = errors + 1;
                    if (errors <= 10)
                        $display("FAIL: running disparity %0d after d=%02h", disp, d2);
                end
            end else begin
                tokens = tokens + 1;
                disp = 0;
                if (q !== token({c12, c02})) begin
                    errors = errors + 1;
                    if (errors <= 10)
                        $display("FAIL: blanking c1c0=%b%b gave %b", c12, c02, q);
                end
            end
        end
    end

    integer n, pass, run;
    reg [31:0] seed;

    task pixel(input [7:0] v);
        begin
            @(posedge clk);
            #1 d = v; de = 1;
        end
    endtask

    task blank(input integer len);
        integer k;
        begin
            for (k = 0; k < len; k = k + 1) begin
                @(posedge clk);
                #1 de = 0; c0 = $random(seed); c1 = $random(seed);
            end
        end
    endtask

    initial begin
        $display("=== TMDS encoder testbench ===");
        seed = 32'h1234_5678;
        repeat (3) @(posedge clk);
        #1 rst_n = 1;
        blank(4);

        // All 256 values in order, four passes (the disparity differs each pass)
        for (pass = 0; pass < 4; pass = pass + 1)
            for (n = 0; n < 256; n = n + 1)
                pixel(n[7:0]);
        blank(8);

        // Long runs of one value, for every value
        for (n = 0; n < 256; n = n + 1) begin
            for (run = 0; run < 40; run = run + 1)
                pixel(n[7:0]);
            blank(2);
        end

        // Random lines: 1-800 pixels, then 1-160 blanking symbols
        for (n = 0; n < 400; n = n + 1) begin
            run = 1 + ({$random(seed)} % 800);
            repeat (run) pixel($random(seed));
            blank(1 + ({$random(seed)} % 160));
        end
        blank(4);

        $display("symbols: %0d data, %0d control; max |disparity| = %0d", checked, tokens, max_disp);
        if (errors == 0 && checked > 0 && tokens > 0)
            $display("ALL TESTS PASSED!");
        else
            $display("FAIL: %0d errors", errors);
        $finish;
    end

endmodule
