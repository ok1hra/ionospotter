`timescale 1 ns / 1 ps

// The control word (cfg word 0): bit 0 run — 0 holds every NCO, CIC, FIR
// and the packer in reset, so a 0 → 1 is the common sync of all slots;
// bit 1 apply — a rising edge loads every slot's new phase increment on
// the same clock; bit 2 the DMA writer on; bit 3 its writes cacheable
// (a ring the ARM maps cached; skr_ram_writer).
//
// A stop drains before it resets (0.9, 2026-12-13): run 1 → 0 first takes
// `flow` down — the first CICs' input valid, so nothing more enters the
// chain — and asserts run_n only FLUSH clocks later, when every CIC, FIR
// and the packer has let out what it held. The FIR and CIC Compilers keep
// part of their pipeline control in shift registers (SRL) that aresetn
// does not clear: reset in the middle of the flow, they let a sample of
// the last run out after the next sync and every time-shared channel
// after it moved by one — on the TRX-duo (125-MHz chain, fractional
// FIRs) six syncs in a row gave six different slips (docs/BOARDS.md);
// the first sync after a bitstream load (SRLs zero) was always right.
// run 0 → 1 releases run_n at once and flow a clock later. A run that
// comes back before FLUSH has passed skips the reset (the chain paused,
// all channels alike, nothing reset) — the agent and skrf hold 0 for
// milliseconds.
module skr_ctrl #
(
  parameter integer FLUSH = 16384       // clocks: 131 µs at 125 MHz
)
(
  input  wire        aclk,
  input  wire        aresetn,
  input  wire [31:0] ctrl,
  output wire        run_n,
  output wire        flow,
  output wire        apply,
  output wire        dma_n,
  output wire        cacheable
);

  // run_n resets every NCO, CIC, filter and the packer: replicated by the
  // tools (a single flip-flop across the chip missed timing with the fast
  // variant, slices 95 %); flow is every first CIC's input valid
  (* max_fanout = 24 *) reg int_run_reg;
  (* max_fanout = 24 *) reg int_flow_reg;
  reg int_dma_reg, int_app_reg, int_pulse_reg, int_cache_reg;
  reg [$clog2(FLUSH+1)-1:0] int_cnt_reg;

  always @(posedge aclk)
  begin
    if(~aresetn)
    begin
      int_run_reg <= 1'b0;
      int_flow_reg <= 1'b0;
      int_cnt_reg <= 0;
      int_dma_reg <= 1'b0;
      int_app_reg <= 1'b0;
      int_pulse_reg <= 1'b0;
      int_cache_reg <= 1'b0;
    end
    else
    begin
      if(ctrl[0])
      begin
        int_run_reg <= 1'b1;
        int_flow_reg <= int_run_reg;
        int_cnt_reg <= 0;
      end
      else
      begin
        int_flow_reg <= 1'b0;
        if(int_cnt_reg != FLUSH) int_cnt_reg <= int_cnt_reg + 1'b1;
        else int_run_reg <= 1'b0;
      end
      int_dma_reg <= ctrl[2];
      int_app_reg <= ctrl[1];
      int_pulse_reg <= ctrl[1] & ~int_app_reg;
      int_cache_reg <= ctrl[3];
    end
  end

  assign run_n = int_run_reg;
  assign flow = int_flow_reg;
  assign apply = int_pulse_reg;
  assign dma_n = int_dma_reg;
  assign cacheable = int_cache_reg;

endmodule
