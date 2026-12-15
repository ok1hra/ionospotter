`timescale 1 ns / 1 ps

// skr_fast against docs/FASTRX.md: run with
//   fpga/sim/run.sh skr_fast_tb
// The last half-band's output is played as the shared chain gives it — a
// 48 kHz vector of every channel (CH_BASE + 4r + 2·ant + iq for the fast
// receivers), one channel a clock, a vector every 2560 clocks — with tones
// on receiver 0's two inputs (B = A·e^{j70°}) and an out-of-band tone on
// receiver 2's. Checked from the words that come out: their tags and
// vector numbers, only the receivers that are on, the passband's gain
// (A at unity), the stopband (15 kHz ≥ 80 dB down), the combination
// (a null ≥ 60 dB deep with ca = 1, cb = −e^{−j70°}), the weights taken
// only after an apply; and off is off (Dan, 2026-12-08): with none on the
// half-bands neither write nor read and no word comes out, a receiver that
// is off is never written or read, one receiver alone works by itself.
// Ends with "PASS" or "FAIL: …".
// VEC: clocks a 48 kHz vector — 2560 at 122.88 MHz, 2604 at 125 MHz
// (SIM_GENERICS="-generic_top VEC=2604" fpga/sim/run.sh skr_fast_tb)
module skr_fast_tb #(parameter integer VEC = 2560);

  localparam integer NF = 4;
  localparam integer N = 16;
  localparam integer NT = N + 2 * NF;
  localparam integer CH = 2 * NT;
  localparam integer CH_W = 6;
  localparam integer CH_BASE = 2 * N;
  localparam integer D_W = 48;
  localparam real FS48 = 48000.0;
  localparam real AMP = 0.25;

  reg aclk = 0, aresetn = 0;
  always #4 aclk = ~aclk;

  reg [D_W-1:0] tdata = 0;
  reg tvalid = 0;
  reg [CH_W-1:0] tuser = 0;
  reg [NF-1:0] en = 0, apply = 0;
  reg [256*NF-1:0] regs = 0;
  wire [63:0] fw_data;
  wire fw_valid;

  skr_fast #(.NF(NF), .CH_W(CH_W), .CH_BASE(CH_BASE), .D_W(D_W), .LSB(23)) dut (
    .aclk(aclk), .aresetn(aresetn),
    .t3_tdata(tdata), .t3_tvalid(tvalid), .t3_tuser(tuser),
    .en(en), .apply(apply), .regs(regs),
    .fw_data(fw_data), .fw_valid(fw_valid));

  integer fails = 0;
  task fail(input string what);
    begin
      $display("FAIL: %s", what);
      fails = fails + 1;
    end
  endtask

  // the receivers' weights (Q4.20 in 32 bits)
  task set_w(input integer r, input real cai, input real caq, input real cbi, input real cbq);
    begin
      regs[256 * r + 32 +: 32] = $rtoi(cai * 1048576.0);
      regs[256 * r + 64 +: 32] = $rtoi(caq * 1048576.0);
      regs[256 * r + 96 +: 32] = $rtoi(cbi * 1048576.0);
      regs[256 * r + 128 +: 32] = $rtoi(cbq * 1048576.0);
    end
  endtask
  task do_apply(input integer r);
    begin
      @(posedge aclk) apply[r] <= 1'b1;
      repeat (4) @(posedge aclk);
      apply[r] <= 1'b0;
    end
  endtask

  // ---- the input: tones per receiver input ----
  real f_r0 = 700.0, f_r2 = 15000.0;
  integer n48 = 0;
  function [D_W-1:0] full(input real x);   // x of full scale → the stage's full precision
    reg signed [23:0] v;
    begin
      v = $rtoi(x * 8388607.0);
      full = {{(D_W-47){v[23]}}, v, 23'd0};
    end
  endfunction
  function real sample(input integer ch, input integer n);
    integer i, r, ant, iq;
    real ph;
    begin
      sample = 0.0;
      if(ch >= CH_BASE && ch < CH_BASE + 4 * NF)
      begin
        i = ch - CH_BASE;
        r = i / 4; ant = (i / 2) % 2; iq = i % 2;
        if(r == 0)
        begin
          ph = 2.0 * 3.14159265358979 * f_r0 * n / FS48 + (ant ? 70.0 * 3.14159265358979 / 180.0 : 0.0);
          sample = iq ? AMP * $sin(ph) : AMP * $cos(ph);
        end
        else if(r == 2)
        begin
          ph = 2.0 * 3.14159265358979 * f_r2 * n / FS48;
          sample = iq ? AMP * $sin(ph) : AMP * $cos(ph);
        end
      end
    end
  endfunction

  integer c, t;
  initial begin
    repeat (20) @(posedge aclk);
    aresetn <= 1'b1;
    forever begin
      for(c = 0; c < CH; c = c + 1)
      begin
        @(posedge aclk);
        tvalid <= 1'b1;
        tuser <= c;
        tdata <= full(sample(c, n48));
      end
      @(posedge aclk) tvalid <= 1'b0;
      repeat (VEC - CH - 1) @(posedge aclk);
      n48 = n48 + 1;
    end
  end

  // ---- the words that come out ----
  localparam integer MAXS = 4096;
  real yi [0:3][0:2][0:MAXS-1];
  real yq [0:3][0:2][0:MAXS-1];
  integer ny [0:3][0:2];
  integer last_vc [0:3];
  integer words = 0, bad_tag = 0, bad_vc = 0;
  integer r_, s_, vc_;
  function real s24(input [23:0] v);
    s24 = $itor($signed(v)) / 8388608.0;
  endfunction
  initial begin
    for(r_ = 0; r_ < 4; r_ = r_ + 1) begin last_vc[r_] = -1; for(s_ = 0; s_ < 3; s_ = s_ + 1) ny[r_][s_] = 0; end
  end
  always @(posedge aclk)
    if(fw_valid)
    begin
      words = words + 1;
      if(fw_data[63:62] != 2'b10) bad_tag = bad_tag + 1;
      r_ = fw_data[61:60];
      s_ = fw_data[59:58];
      vc_ = {fw_data[55:48], fw_data[57:56]};
      if(s_ > 2) bad_tag = bad_tag + 1;
      if(s_ == 0)
      begin
        if(last_vc[r_] >= 0 && vc_ != ((last_vc[r_] + 1) & 1023)) bad_vc = bad_vc + 1;
        last_vc[r_] = vc_;
      end
      if(ny[r_][s_] < MAXS)
      begin
        // memory byte order: byte 0 = I[23:16] … byte 5 = Q[7:0]
        yi[r_][s_][ny[r_][s_]] = s24({fw_data[7:0], fw_data[15:8], fw_data[23:16]});
        yq[r_][s_][ny[r_][s_]] = s24({fw_data[31:24], fw_data[39:32], fw_data[47:40]});
        ny[r_][s_] = ny[r_][s_] + 1;
      end
    end

  // the power of stream (r, s) at f over its samples [a, a + n), dB of full scale
  function real tone_db(input integer r, input integer s, input real f, input integer a, input integer n);
    real re, im, ph, w;
    integer k;
    begin
      re = 0; im = 0;
      for(k = 0; k < n; k = k + 1)
      begin
        w = 0.5 - 0.5 * $cos(2.0 * 3.14159265358979 * (k + 0.5) / n);
        ph = -2.0 * 3.14159265358979 * f * (a + k) / 12000.0;
        re = re + w * (yi[r][s][a + k] * $cos(ph) - yq[r][s][a + k] * $sin(ph));
        im = im + w * (yi[r][s][a + k] * $sin(ph) + yq[r][s][a + k] * $cos(ph));
      end
      tone_db = 10.0 * $log10((re * re + im * im) / (0.25 * n * n) + 1e-30);
    end
  endfunction

  // activity inside: writes into the delay lines and reads of them (each
  // half-band's issue stage), in all and of receivers that are off
  // (a round under way when en changes finishes with the mask it started
  // with: 6 vectors after a change are not counted)
  integer act = 0, leak = 0, quiet = 0;
  reg [NF-1:0] en_was = 0;
  always @(posedge aclk)
    if(aresetn)
    begin
      if(en != en_was) quiet = 6 * VEC;
      else if(quiet) quiet = quiet - 1;
      en_was = en;
      if(dut.in_we) begin act = act + 1; if(!quiet && !en[dut.in_idx / 4]) leak = leak + 1; end
      if(dut.hb1.v0) begin act = act + 1; if(!quiet && !en[dut.hb1.s0 / 4]) leak = leak + 1; end
      if(dut.hb2.v0) begin act = act + 1; if(!quiet && !en[dut.hb2.s0 / 4]) leak = leak + 1; end
      if(dut.h1_valid && !quiet && !en[dut.h1_idx / 4]) leak = leak + 1;
    end

  real a0, y0, null_db, alias_db, a1;
  integer m0, idle_act, idle_words, w0, n0, n2;
  initial begin
    // nothing on: 40 vectors (0.83 ms) without a write, a read or a word
    wait(aresetn);
    repeat (40 * VEC) @(posedge aclk);
    idle_act = act; idle_words = words;
    if(idle_act != 0) fail($sformatf("none on: %0d writes/reads in the half-bands", idle_act));
    if(idle_words != 0) fail($sformatf("none on: %0d words out", idle_words));
    // receivers 0 and 2 on, 0 with y = A; 1 and 3 off
    set_w(0, 1.0, 0.0, 0.0, 0.0);
    set_w(2, 1.0, 0.0, 0.0, 0.0);
    en = 4'b0101;
    wait(ny[0][2] >= 600);
    if(ny[1][0] != 0 || ny[3][0] != 0) fail("words of a receiver that is off");
    a0 = tone_db(0, 0, 700.0, 300, 256);
    y0 = tone_db(0, 2, 700.0, 300, 256);
    if(a0 > -12.04 + 0.1 || a0 < -12.04 - 0.1)
      fail($sformatf("A at 700 Hz %.2f dB of full scale, not -12.04 (unity gain)", a0));
    if(y0 - a0 > 0.05 || y0 - a0 < -0.05) fail($sformatf("y = A: %.2f dB against A", y0 - a0));
    alias_db = tone_db(2, 0, 15000.0 - 12000.0, 300, 256);   // 15 kHz would fold to +3 kHz
    if(alias_db > -12.04 - 80.0) fail($sformatf("15 kHz at %.1f dB: not 80 dB down", alias_db));
    // the null: the weights written, taken only after the apply
    m0 = ny[0][2];
    set_w(0, 1.0, 0.0, -$cos(70.0 * 3.14159265358979 / 180.0), $sin(70.0 * 3.14159265358979 / 180.0));
    wait(ny[0][2] >= m0 + 300);
    if(tone_db(0, 2, 700.0, m0 + 20, 256) < y0 - 0.1) fail("the weights taken without an apply");
    do_apply(0);
    m0 = ny[0][2];
    wait(ny[0][2] >= m0 + 300);
    null_db = tone_db(0, 2, 700.0, m0 + 20, 256) - y0;
    if(null_db > -60.0) fail($sformatf("the null only %.1f dB deep", null_db));
    // receiver 1 alone (on while 0 and 2 go off): its words come, theirs stop
    n0 = ny[0][2]; n2 = ny[2][2];
    set_w(1, 1.0, 0.0, 0.0, 0.0);
    en = 4'b0010;
    wait(ny[1][2] >= 300);
    if(ny[0][2] > n0 + 2 || ny[2][2] > n2 + 2) fail("receivers 0 and 2 still sending once off");
    a1 = tone_db(1, 0, 700.0, 20, 256);                    // no signal on receiver 1's inputs
    if(a1 > -100.0) fail($sformatf("receiver 1 hears %.1f dB on silent inputs (another's data?)", a1));
    if(leak) fail($sformatf("%0d writes/reads of a receiver that was off", leak));
    if(bad_tag) fail($sformatf("%0d words with a bad tag", bad_tag));
    if(bad_vc) fail($sformatf("%0d vector numbers out of step", bad_vc));
    $display("A %.2f dB, y/A %.3f dB, 15 kHz %.1f dB, null %.1f dB, %0d words; idle %0d, leaks %0d, rx1 alone %.1f dB",
             a0, y0 - a0, alias_db, null_db, words, idle_act, leak, a1);
    if(fails == 0) $display("PASS");
    $finish;
  end

  initial begin
    #2000000000;
    $display("FAIL: timeout");
    $finish;
  end

endmodule
