`timescale 1ns / 1ps
// =============================================================================
// tb_uart_rx.v - uart_rx on its own: bytes, a break and a framing error
// =============================================================================
// A byte without its stop bit is dropped, and the receiver must then wait for
// the line to go high: a line held low (a break) is not a string of start
// bits, and the byte after it has to arrive whole.
// =============================================================================

module tb_uart_rx;

    localparam integer BIT_NS = 8680;   // 434 clocks

    reg        clk    = 1'b0;
    reg        rst_n  = 1'b0;
    reg        rx_pin = 1'b1;
    reg        rx_clear = 1'b0;
    wire [7:0] rx_data;
    wire       rx_ready;
    always #10 clk = ~clk;

    uart_rx uut (
        .clk      (clk),
        .rst_n    (rst_n),
        .rx_pin   (rx_pin),
        .rx_clear (rx_clear),
        .rx_data  (rx_data),
        .rx_ready (rx_ready)
    );

    // Received bytes, taken as they come
    integer   count = 0;
    reg [7:0] last  = 8'd0;
    always @(posedge clk) begin
        rx_clear <= 1'b0;
        if (rx_ready && !rx_clear) begin
            last     <= rx_data;
            count    <= count + 1;
            rx_clear <= 1'b1;
        end
    end

    task send(input [7:0] b, input stop);
        integer i;
        begin
            rx_pin = 1'b0;
            #(BIT_NS);
            for (i = 0; i < 8; i = i + 1) begin
                rx_pin = b[i];
                #(BIT_NS);
            end
            rx_pin = stop;
            #(BIT_NS);
        end
    endtask

    integer errors = 0;

    task check(input integer want_count, input [7:0] want_last);
        begin
            #(BIT_NS);
            if (count !== want_count || last !== want_last) begin
                $display("FAIL: %0d bytes, last %h (want %0d, %h)",
                         count, last, want_count, want_last);
                errors = errors + 1;
            end
        end
    endtask

    integer n;

    initial begin
        $display("=== uart_rx testbench ===");
        #100 rst_n = 1'b1;
        #(BIT_NS);

        send(8'h41, 1'b1);
        send(8'hA5, 1'b1);              // back to back
        check(2, 8'hA5);

        // Breaks of 10 to 25 bit times, then a byte right after each
        for (n = 10; n <= 25; n = n + 1) begin
            rx_pin = 1'b0;
            #(BIT_NS * n);
            rx_pin = 1'b1;
            #(BIT_NS * 2);
            send(8'h50 + n, 1'b1);
            check(2 + (n - 9), 8'h50 + n);
        end

        // A byte whose stop bit is low, then a good one
        send(8'h33, 1'b0);
        rx_pin = 1'b1;
        #(BIT_NS);
        send(8'h7E, 1'b1);
        check(19, 8'h7E);

        if (errors == 0)
            $display("ALL TESTS PASSED!");
        $finish;
    end

endmodule
