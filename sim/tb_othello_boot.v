`timescale 1ns / 1ps
// =============================================================================
// tb_othello_boot.v - Boots othello_embedded and checks its first UART output,
// up to the menu. Written to diagnose a reboot loop seen on real hardware.
// =============================================================================

module tb_othello_boot;

    parameter CLK_PERIOD  = 20;    // 50 MHz
    parameter BAUD_RATE   = 115200;
    parameter BIT_NS      = 1_000_000_000 / BAUD_RATE;
    parameter BIT_HALF_NS = BIT_NS / 2;

    reg        clk = 0;
    reg        rst_btn = 1;
    reg        user_btn = 0;
    wire [1:0] led;
    wire       uart_tx_pin;

    always #(CLK_PERIOD/2) clk = ~clk;

    fpga_top #(
        .INIT_FILE("examples/othello_embedded/othello.hex")
    ) uut (
        .clk      (clk),
        .rst_btn  (rst_btn),
        .user_btn (user_btn),
        .led      (led),
        .uart_tx  (uart_tx_pin),
        .uart_rx  (1'b1)
    );

    task recv_byte;
        output [7:0] data;
        integer i;
        begin
            @(negedge uart_tx_pin);
            #(BIT_HALF_NS);
            data = 8'h00;
            for (i = 0; i < 8; i = i + 1) begin
                #(BIT_NS);
                data[i] = uart_tx_pin;
            end
            #(BIT_NS + BIT_HALF_NS);
        end
    endtask

    reg [7:0] rx_val;

    initial begin
        rst_btn = 1;
        repeat(5) @(posedge clk);
        rst_btn = 0;
        $display("=== othello_embedded boot capture ===");
    end

    // The UART output up to the menu, compared byte by byte. A program that
    // restarts itself (the reboot loop this was written for) prints its first
    // lines again and fails here.
    localparam integer LEN = 115;
    localparam [8*LEN-1:0] WANT = {
        "Othello AI (USB keyboard edition)\015\n",
        "Type a square like d3 on the USB keyboard to place a stone.\015\n",
        "\015\n=== New game ===\015"};
    integer n;

    initial begin
        for (n = 0; n < LEN; n = n + 1) begin
            recv_byte(rx_val);
            $write("%c", rx_val);
            if (rx_val !== WANT[8*(LEN-1-n) +: 8]) begin
                $display("\nFAIL: character %0d is %h, want %h", n, rx_val,
                         WANT[8*(LEN-1-n) +: 8]);
                $finish;
            end
        end
        $display("\nALL TESTS PASSED!");
        $finish;
    end

    initial begin
        #50_000_000; // 50 ms
        $display("\nFAIL: timed out");
        $finish;
    end

endmodule
