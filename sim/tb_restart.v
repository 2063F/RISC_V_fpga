`timescale 1ns / 1ps
// =============================================================================
// tb_restart.v - A trap to _start while hart 1 runs restarts the program
// =============================================================================
// Runs sim/restart_test.hex on a two-hart cpu_top. While hart 1 runs, data
// loads from the ROM read as 0, so crt0.S has to stop it before it copies
// .data and .rodata. The program reports in the LED register (0x8000_0020).
// =============================================================================

module tb_restart;

    reg clk   = 1'b0;
    reg rst_n = 1'b0;
    always #10 clk = ~clk;

    wire [31:0] mem_addr, mem_write_data;
    wire        mem_write_en;

    cpu_top #(
        .INIT_FILE ("sim/restart_test.hex"),
        .NUM_HARTS (2)
    ) uut (
        .clk            (clk),
        .rst_n          (rst_n),
        .mem_addr       (mem_addr),
        .mem_write_data (mem_write_data),
        .mem_write_en   (mem_write_en),
        .mem_read_en    (),
        .mem_read_data  (32'd0),
        .uart_tx_pin    (),
        .uart_rx_pin    (1'b1),
        .debug_pc       (),
        .debug_x1       ()
    );

    reg hart1_ran = 1'b0;

    always @(posedge clk) if (rst_n) begin
        if (uut.hart1_run)
            hart1_ran <= 1'b1;
        if (mem_write_en && mem_addr == 32'h8000_0020) begin
            if (!hart1_ran)
                $display("FAIL: hart 1 was never started");
            else if (mem_write_data != 32'd1)
                $display("FAIL: .rodata, .data or .bss is wrong after the restart");
            else
                $display("ALL TESTS PASSED!");
            $finish;
        end
    end

    initial begin
        $display("=== restart with hart 1 running ===");
        repeat (5) @(posedge clk);
        rst_n = 1'b1;
        repeat (20000) @(posedge clk);
        $display("FAIL: timed out");
        $finish;
    end

endmodule
