`timescale 1ns / 1ps
// =============================================================================
// tmds_encoder.v - TMDS 8b/10b encoder for one DVI/HDMI channel
// =============================================================================
// Implements the encoder of the DVI 1.0 specification (section 3.2.2), which
// HDMI uses for video (DVI mode: video only, no data islands or audio).
//
// While de = 1, each 8-bit pixel component d becomes a 10-bit symbol:
//   1. Transition minimising: q_m[0] = d[0], q_m[i] = q_m[i-1] XOR d[i] (or
//      XNOR, chosen to give fewer transitions), q_m[8] = 1 for XOR, 0 for XNOR.
//   2. DC balancing: q_m[7:0] is sent inverted (q_out[9] = 1) when that moves
//      the running disparity (ones minus zeros sent so far) back towards 0.
// While de = 0 (blanking) the symbol is one of four control tokens selected
// by {c1, c0} (HSYNC and VSYNC on channel 0, 0 on channels 1 and 2), and the
// running disparity is reset to 0.
//
// q_out[0] is the first bit on the wire.
//
// Two register stages: d/de/c0/c1 in, q_out two clocks later (the same for
// every channel, so the three channels stay aligned).
// =============================================================================

module tmds_encoder (
    input  wire       clk,      // pixel clock
    input  wire       rst_n,
    input  wire [7:0] d,        // pixel component (used while de = 1)
    input  wire       de,       // 1 = active video, 0 = blanking
    input  wire       c0,       // control bits (used while de = 0)
    input  wire       c1,
    output reg  [9:0] q_out
);

    // ---- Stage 1: transition minimising ------------------------------------
    function [3:0] ones8;
        input [7:0] v;
        integer k;
        begin
            ones8 = 4'd0;
            for (k = 0; k < 8; k = k + 1)
                ones8 = ones8 + {3'd0, v[k]};
        end
    endfunction

    wire [3:0] n1_d    = ones8(d);
    wire       use_xnor = (n1_d > 4'd4) || (n1_d == 4'd4 && !d[0]);

    reg  [8:0] qm_next;
    integer i;
    always @(*) begin
        qm_next[0] = d[0];
        for (i = 1; i < 8; i = i + 1)
            qm_next[i] = use_xnor ? ~(qm_next[i-1] ^ d[i]) : (qm_next[i-1] ^ d[i]);
        qm_next[8] = ~use_xnor;
    end

    reg [8:0] q_m;
    reg       de_q, c0_q, c1_q;
    always @(posedge clk) begin
        if (!rst_n) begin
            q_m  <= 9'd0;
            de_q <= 1'b0;
            c0_q <= 1'b0;
            c1_q <= 1'b0;
        end else begin
            q_m  <= qm_next;
            de_q <= de;
            c0_q <= c0;
            c1_q <= c1;
        end
    end

    // ---- Stage 2: DC balancing ---------------------------------------------
    // Running disparity in units of one bit; it stays within about +-10, so
    // 5 bits signed would do. 6 bits leaves headroom.
    reg  signed [5:0] cnt;

    wire [3:0]        n1_q  = ones8(q_m[7:0]);
    wire signed [5:0] diff  = $signed({2'b00, n1_q}) - $signed(6'd4); // (ones - zeros) / 2
    wire signed [5:0] diff2 = diff <<< 1;                             // ones - zeros of q_m[7:0]

    always @(posedge clk) begin
        if (!rst_n) begin
            q_out <= 10'd0;
            cnt   <= 6'sd0;
        end else if (!de_q) begin
            cnt <= 6'sd0;
            case ({c1_q, c0_q})
                2'b00:   q_out <= 10'b1101010100;
                2'b01:   q_out <= 10'b0010101011;
                2'b10:   q_out <= 10'b0101010100;
                default: q_out <= 10'b1010101011;
            endcase
        end else if (cnt == 6'sd0 || diff == 6'sd0) begin
            q_out <= {~q_m[8], q_m[8], q_m[8] ? q_m[7:0] : ~q_m[7:0]};
            cnt   <= q_m[8] ? cnt + diff2 : cnt - diff2;
        end else if ((cnt > 0 && diff > 0) || (cnt < 0 && diff < 0)) begin
            q_out <= {1'b1, q_m[8], ~q_m[7:0]};
            cnt   <= cnt + (q_m[8] ? 6'sd2 : 6'sd0) - diff2;
        end else begin
            q_out <= {1'b0, q_m[8], q_m[7:0]};
            cnt   <= cnt - (q_m[8] ? 6'sd0 : 6'sd2) + diff2;
        end
    end

endmodule
