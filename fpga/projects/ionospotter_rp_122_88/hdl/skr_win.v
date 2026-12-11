`timescale 1 ns / 1 ps

// The unity-gain window of a FIR Compiler's full-precision output, as the
// packer takes it (skr_pack's WIN): bits [LSB+23:LSB] — the coefficients
// have LSB fractional bits — saturated to 24 bits when the bits above are
// not all copies of its sign. Between the 125-MHz chain's fractional FIRs
// and the FIR ÷2 (docs/BOARDS.md "125 MHz to exact rates"). The handshake
// passes through: wires and a comparator, no register.
module skr_win #
(
  parameter integer D_W = 48,         // the input tdata (whole bytes)
  parameter integer LSB = 23
)
(
  input  wire [D_W-1:0] s_axis_tdata,
  input  wire           s_axis_tvalid,
  output wire           s_axis_tready,
  output wire [23:0]    m_axis_tdata,
  output wire           m_axis_tvalid,
  input  wire           m_axis_tready
);

  wire [D_W-1-LSB-23:0] above = s_axis_tdata[D_W-1:LSB+23];

  assign m_axis_tdata = (&above | ~|above) ? s_axis_tdata[LSB+23:LSB] :
                        above[D_W-1-LSB-23] ? 24'h800000 : 24'h7fffff;
  assign m_axis_tvalid = s_axis_tvalid;
  assign s_axis_tready = m_axis_tready;

endmodule
