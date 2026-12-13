`timescale 1 ns / 1 ps
// skr_ctrl 0.9: a stop takes flow down at once and run_n FLUSH clocks later;
// a start releases run_n at once and flow a clock later; a run back before
// FLUSH skips the reset.
module skr_ctrl_tb;
  localparam FLUSH = 16;
  reg clk = 0, rstn = 0;
  always #4 clk = ~clk;
  reg [31:0] ctrl = 0;
  wire run_n, flow, apply, dma_n, cacheable;
  skr_ctrl #(.FLUSH(FLUSH)) dut (.aclk(clk), .aresetn(rstn), .ctrl(ctrl), .run_n(run_n), .flow(flow),
                                 .apply(apply), .dma_n(dma_n), .cacheable(cacheable));
  integer fails = 0, i, t_flow, t_run;
  task check(input cond, input [255:0] what);
    if (!cond) begin fails = fails + 1; $display("FAIL: %0s at %0t", what, $time); end
  endtask
  initial begin
    repeat (3) @(posedge clk);
    rstn <= 1;
    repeat (3) @(posedge clk);
    check(!run_n && !flow, "held after power-on");
    // start: run_n first, flow one clock later
    @(posedge clk) ctrl <= 32'd1;
    #1 check(!run_n, "run_n not before ctrl is seen");
    @(posedge clk); #1 check(run_n && !flow, "run_n released, flow not yet");
    @(posedge clk); #1 check(run_n && flow, "flow one clock after run_n");
    repeat (10) @(posedge clk);
    // stop: flow at once, run_n after FLUSH
    @(posedge clk) ctrl <= 32'd0;
    t_flow = -1; t_run = -1;
    for (i = 0; i < FLUSH + 10; i = i + 1) begin
      @(posedge clk); #1;
      if (t_flow < 0 && !flow) t_flow = i;
      if (t_run < 0 && !run_n) t_run = i;
    end
    check(t_flow == 0, "flow down the clock ctrl is seen");
    check(t_run - t_flow == FLUSH, "run_n down FLUSH clocks after flow");
    $display("stop: flow down after %0d, run_n after %0d clocks", t_flow, t_run);
    // a short stop: no reset
    @(posedge clk) ctrl <= 32'd1;
    repeat (5) @(posedge clk);
    @(posedge clk) ctrl <= 32'd0;
    repeat (FLUSH / 2) @(posedge clk);
    #1 check(run_n && !flow, "short stop: paused, not reset");
    @(posedge clk) ctrl <= 32'd1;
    for (i = 0; i < FLUSH * 2; i = i + 1) begin @(posedge clk); #1 check(run_n, "short stop never resets"); end
    check(flow, "short stop: flow back");
    // the other bits pass as before
    @(posedge clk) ctrl <= 32'b1111;
    @(posedge clk); #1 check(dma_n && cacheable && apply, "dma, cacheable, apply pulse");
    @(posedge clk); #1 check(!apply, "apply is one clock");
    if (fails == 0) $display("PASS"); else $display("FAIL: %0d", fails);
    $finish;
  end
endmodule
