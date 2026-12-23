`timescale 1ns / 1ps
// Control signals of the decoder for LBU and LB
`include "riscv_defines.vh"

module tb_lbu_check;
    reg [31:0] inst;
    wire [4:0] rs1, rs2, rd;
    wire       reg_write;
    wire [2:0] imm_type;
    wire [4:0] alu_op;
    wire       alu_src_b, branch, jump, mem_read, mem_write;
    wire [1:0] wb_sel;

    instruction_decoder dec (
        .inst(inst), .rs1(rs1), .rs2(rs2), .rd(rd),
        .reg_write(reg_write), .imm_type(imm_type), .alu_op(alu_op),
        .alu_src_b(alu_src_b), .branch(branch), .jump(jump),
        .mem_read(mem_read), .mem_write(mem_write), .wb_sel(wb_sel)
    );

    integer errors = 0;

    // Both are loads: rd <- memory at rs1 + immediate
    task check(input [4:0] want_rd, input [2:0] want_funct3);
        begin
            #1;
            $display("inst=%h: funct3=%03b rd=%0d rs1=%0d mem_read=%b wb_sel=%0d alu_src_b=%b alu_op=%0d",
                     inst, inst[14:12], rd, rs1, mem_read, wb_sel, alu_src_b, alu_op);
            if (inst[14:12] !== want_funct3 || rd !== want_rd || rs1 !== 5'd1 ||
                reg_write !== 1'b1 || mem_read !== 1'b1 || mem_write !== 1'b0 ||
                branch !== 1'b0 || jump !== 1'b0 || imm_type !== `IMM_I ||
                alu_op !== `ALU_ADD || alu_src_b !== 1'b1 || wb_sel !== `WB_MEM) begin
                $display("FAIL: wrong control signals");
                errors = errors + 1;
            end
        end
    endtask

    initial begin
        inst = 32'h0080C703;    // LBU x14, 8(x1)
        check(5'd14, `FUNCT3_BYTEU);
        inst = 32'h00808683;    // LB  x13, 8(x1)
        check(5'd13, `FUNCT3_BYTE);

        if (errors == 0)
            $display("ALL TESTS PASSED!");
        $finish;
    end
endmodule
