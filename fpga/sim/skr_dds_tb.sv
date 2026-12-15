`timescale 1 ns / 1 ps

// skr_dds (two DSPs) against Pavel Demin's dds (three) on the same pinc:
// the same 48-bit word every clock, through resets, pinc steps, both signs
// (fpga/sim/run.sh skr_dds_tb). Ends with "PASS" or "FAIL: …".
module skr_dds_tb;

  reg aclk = 0;
  always #4 aclk = ~aclk;

  reg aresetn = 0;
  reg [31:0] pinc = 0;
  wire [47:0] ref_p, our_p, ref_n, our_n;

  dds #(.NEGATIVE_SINE("FALSE")) ref_0 (.aclk(aclk), .aresetn(aresetn), .pinc(pinc), .dout(ref_p));
  skr_dds #(.NEGATIVE_SINE("FALSE")) our_0 (.aclk(aclk), .aresetn(aresetn), .pinc(pinc), .dout(our_p));
  dds #(.NEGATIVE_SINE("TRUE")) ref_1 (.aclk(aclk), .aresetn(aresetn), .pinc(pinc), .dout(ref_n));
  skr_dds #(.NEGATIVE_SINE("TRUE")) our_1 (.aclk(aclk), .aresetn(aresetn), .pinc(pinc), .dout(our_n));

  integer errors = 0, n = 0, i;

  always @(posedge aclk)
    if(aresetn)
    begin
      n = n + 1;
      if(ref_p !== our_p || ref_n !== our_n)
      begin
        errors = errors + 1;
        if(errors < 10) $display("FAIL: clock %0d pinc %h: %h/%h vs %h/%h", n, pinc, our_p, our_n, ref_p, ref_n);
      end
    end

  initial
  begin
    // past glbl's GSR (100 ns): it holds the DSP48E1's registers, not fabric's
    repeat (40) @(posedge aclk);
    aresetn <= 1;
    // a few fixed tones (7.050 MHz, 14.025 MHz at 125 MHz; near 0, near Nyquist)
    for(i = 0; i < 400; i = i + 1)
    begin
      case(i % 8)
        0: pinc <= 32'd242236047;   // 7.05 MHz / 125 MHz * 2^32
        1: pinc <= 32'd481895956;   // 14.025 MHz
        2: pinc <= 32'd1;
        3: pinc <= 32'h7fffffff;
        default: pinc <= $urandom;
      endcase
      repeat (1 + ($urandom % 3000)) @(posedge aclk);
      if(i % 50 == 49)
      begin
        aresetn <= 0;
        repeat (3) @(posedge aclk);
        aresetn <= 1;
      end
    end
    if(errors == 0) $display("PASS: %0d clocks equal, both signs", n);
    else $display("FAIL: %0d of %0d clocks differ", errors, n);
    $finish;
  end


endmodule
