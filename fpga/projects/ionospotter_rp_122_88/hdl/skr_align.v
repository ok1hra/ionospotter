`timescale 1 ns / 1 ps

// The two ADC lanes on one 16-bit scale (docs/BOARDS.md "14 bits on 16
// pins"). axis_red_pitaya_adc sign-extends an ADC_W-bit sample into its
// 16-bit lane; a 14-bit board (STEMlab 125-14) then reads ±8192 at full
// scale where a 16-bit one (122.88-16, TRX-duo) reads ±32768. Shifted left
// by 16 − ADC_W, every board's full scale is the same 16-bit word, so the
// mixers, the gains, the packer's peaks and every dBFS downstream are the
// same numbers on every board. Wires only: no register, no cost.
module skr_align #
(
  parameter integer ADC_W = 16
)
(
  input  wire [31:0] din,
  output wire [31:0] dout
);

  localparam integer S = 16 - ADC_W;

  generate
    if(S == 0)
    begin : SAME
      assign dout = din;
    end
    else
    begin : SHIFT
      assign dout = {din[31-S:16], {S{1'b0}}, din[15-S:0], {S{1'b0}}};
    end
  endgenerate

endmodule
