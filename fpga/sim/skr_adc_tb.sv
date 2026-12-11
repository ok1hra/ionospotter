`timescale 1 ns / 1 ps

// The ADC's way into the chain on a 14-bit and a 16-bit board, and the
// unity-gain window of the 125-MHz chain (docs/BOARDS.md): run with
//   fpga/sim/run.sh skr_adc_tb
// - pins -> axis_red_pitaya_adc (Pavel's, ADC_DATA_WIDTH 14 / 16) ->
//   skr_align: a 14-bit converter's full scale reads 16'h7ffc / 16'h8000,
//   a 16-bit one's 16'h7fff / 16'h8000, every value the 16-bit one's
//   with the two low bits zero;
// - skr_pack's clip flags at ADC_W 14 and 16 (16'h7ffc is a clip only
//   for the 14-bit converter);
// - skr_win: the window [46:23], saturated both ways.
// Ends with "PASS" or "FAIL: …".
module skr_adc_tb;

  reg aclk = 0;
  always #4 aclk = ~aclk;

  integer errors = 0;
  task automatic fail(input string m);
    errors = errors + 1;
    if(errors < 20) $display("FAIL: %s", m);
  endtask

  // ---- pins -> core -> align ----
  reg [15:0] pa = 0, pb = 0;
  wire [31:0] c14, c16, a14, a16;
  wire csn14, csn16, v14, v16;
  axis_red_pitaya_adc #(.ADC_DATA_WIDTH(14)) core14 (.aclk(aclk), .adc_csn(csn14),
    .adc_dat_a(pa), .adc_dat_b(pb), .m_axis_tvalid(v14), .m_axis_tdata(c14));
  axis_red_pitaya_adc #(.ADC_DATA_WIDTH(16)) core16 (.aclk(aclk), .adc_csn(csn16),
    .adc_dat_a(pa), .adc_dat_b(pb), .m_axis_tvalid(v16), .m_axis_tdata(c16));
  skr_align #(.ADC_W(14)) al14 (.din(c14), .dout(a14));
  skr_align #(.ADC_W(16)) al16 (.din(c16), .dout(a16));

  // ---- the packer's clip flags ----
  reg aresetn = 0;
  reg [31:0] adc = 0;
  wire [31:0] fl14, fl16, pk14, pk16;
  wire [63:0] tk14, tk16, od14, od16;
  wire ov14, ov16;
  wire [23:0] td14 [3], td16 [3];
  wire tv14 [3], tv16 [3];
  wire [47:0] z48 = 48'd0;

  skr_pack #(.N(4), .CH_W(3), .D_W0(48), .D_W1(48), .D_W2(48), .D_W3(48), .LSB(23), .ADC_W(14)) p14 (
    .aclk(aclk), .aresetn(aresetn),
    .mask_0(4'd0), .mask_1(4'd0), .mask_2(4'd0), .mask_3(4'd0),
    .shifts(32'd0), .adc_data(adc),
    .s_axis_0_tdata(z48), .s_axis_0_tvalid(1'b0), .s_axis_0_tuser(3'd0),
    .s_axis_1_tdata(z48), .s_axis_1_tvalid(1'b0), .s_axis_1_tuser(3'd0),
    .s_axis_2_tdata(z48), .s_axis_2_tvalid(1'b0), .s_axis_2_tuser(3'd0),
    .s_axis_3_tdata(z48), .s_axis_3_tvalid(1'b0), .s_axis_3_tuser(3'd0),
    .fw_data(64'd0), .fw_valid(1'b0),
    .m_axis_0_tdata(td14[0]), .m_axis_0_tvalid(tv14[0]), .m_axis_0_tready(1'b1),
    .m_axis_1_tdata(td14[1]), .m_axis_1_tvalid(tv14[1]), .m_axis_1_tready(1'b1),
    .m_axis_2_tdata(td14[2]), .m_axis_2_tvalid(tv14[2]), .m_axis_2_tready(1'b1),
    .m_axis_tdata(od14), .m_axis_tvalid(ov14), .m_axis_tready(1'b1),
    .flags(fl14), .peaks(pk14), .ticks(tk14)
  );
  skr_pack #(.N(4), .CH_W(3), .D_W0(48), .D_W1(48), .D_W2(48), .D_W3(48), .LSB(23), .ADC_W(16)) p16 (
    .aclk(aclk), .aresetn(aresetn),
    .mask_0(4'd0), .mask_1(4'd0), .mask_2(4'd0), .mask_3(4'd0),
    .shifts(32'd0), .adc_data(adc),
    .s_axis_0_tdata(z48), .s_axis_0_tvalid(1'b0), .s_axis_0_tuser(3'd0),
    .s_axis_1_tdata(z48), .s_axis_1_tvalid(1'b0), .s_axis_1_tuser(3'd0),
    .s_axis_2_tdata(z48), .s_axis_2_tvalid(1'b0), .s_axis_2_tuser(3'd0),
    .s_axis_3_tdata(z48), .s_axis_3_tvalid(1'b0), .s_axis_3_tuser(3'd0),
    .fw_data(64'd0), .fw_valid(1'b0),
    .m_axis_0_tdata(td16[0]), .m_axis_0_tvalid(tv16[0]), .m_axis_0_tready(1'b1),
    .m_axis_1_tdata(td16[1]), .m_axis_1_tvalid(tv16[1]), .m_axis_1_tready(1'b1),
    .m_axis_2_tdata(td16[2]), .m_axis_2_tvalid(tv16[2]), .m_axis_2_tready(1'b1),
    .m_axis_tdata(od16), .m_axis_tvalid(ov16), .m_axis_tready(1'b1),
    .flags(fl16), .peaks(pk16), .ticks(tk16)
  );

  // ---- the window ----
  reg [47:0] wd = 0;
  wire [23:0] wo;
  wire wv, wr;
  skr_win #(.D_W(48), .LSB(23)) win (.aclk(aclk), .s_axis_tdata(wd), .s_axis_tvalid(1'b1), .s_axis_tready(wr),
    .m_axis_tdata(wo), .m_axis_tvalid(wv), .m_axis_tready(1'b1));

  // the core's own sample (two's complement, ADC_W bits) from a pin word
  function automatic integer core_val(input [15:0] pins, input integer w);
    integer d, low;
    begin
      d = pins >> (16 - w);
      // the core inverts all bits but the sign
      low = (~d) & ((1 << (w - 1)) - 1);
      core_val = ((d >> (w - 1)) & 1) ? low - (1 << (w - 1)) : low;
    end
  endfunction

  integer i, v, e;
  reg [15:0] p;
  initial
  begin
    // pins: walk a few values on both lanes
    for(i = 0; i < 2000; i = i + 1)
    begin
      p = (i < 4) ? (i == 0 ? 16'h0000 : i == 1 ? 16'hffff : i == 2 ? 16'h8000 : 16'h7fff)
                  : $urandom;
      pa <= p; pb <= ~p;
      @(posedge aclk); @(posedge aclk); #1;
      // 14-bit board: the core's sample, two zeros under it
      v = core_val(p, 14) * 4;
      if($signed(a14[15:0]) !== v) fail($sformatf("14-bit IN1 pins %h: %h, want %0d", p, a14[15:0], v));
      v = core_val(~p, 14) * 4;
      if($signed(a14[31:16]) !== v) fail($sformatf("14-bit IN2 pins %h: %h, want %0d", ~p, a14[31:16], v));
      if(a14[1:0] !== 2'b00 || a14[17:16] !== 2'b00) fail("14-bit: low bits not zero");
      // 16-bit board: unchanged
      v = core_val(p, 16);
      if($signed(a16[15:0]) !== v) fail($sformatf("16-bit IN1 pins %h: %h, want %0d", p, a16[15:0], v));
      if(a16 !== c16) fail("16-bit: align changed the word");
    end
    // full scale on the 14-bit board reads the 16-bit scale's ends
    pa <= 16'h0000; @(posedge aclk); @(posedge aclk); #1;
    if(a14[15:0] !== 16'h7ffc) fail($sformatf("14-bit +FS %h", a14[15:0]));
    pa <= 16'hffff; @(posedge aclk); @(posedge aclk); #1;
    if(a14[15:0] !== 16'h8000) fail($sformatf("14-bit -FS %h", a14[15:0]));

    // clip flags: sticky until the sync
    repeat (4) @(posedge aclk);
    aresetn <= 1;
    adc <= {16'h0000, 16'h7ff8}; repeat (4) @(posedge aclk);
    if(fl14[1] | fl16[1]) fail("0x7ff8 flagged as a clip");
    adc <= {16'h0000, 16'h7ffc}; repeat (4) @(posedge aclk);
    if(!fl14[1]) fail("14-bit: 0x7ffc (full scale) not a clip");
    if(fl16[1]) fail("16-bit: 0x7ffc flagged as a clip");
    adc <= {16'h8000, 16'h0000}; repeat (4) @(posedge aclk);
    if(!fl14[2] || !fl16[2]) fail("0x8000 on IN2 not a clip");
    adc <= {16'h0000, 16'h7fff}; repeat (4) @(posedge aclk);
    if(!fl16[1]) fail("16-bit: 0x7fff not a clip");

    // the window
    for(i = 0; i < 8; i = i + 1)
    begin
      case(i)
        0: begin wd = {{24{1'b0}}, 24'h123456} << 23; e = 24'h123456; end
        1: begin wd = 48'hffffffffffff << 23; e = 24'hffffff; end            // -1
        2: begin wd = (48'd1 << 47) >> 0; e = 24'h800000; end               // far negative
        3: begin wd = 48'd1 << 45; e = 24'h400000; end                      // 0.5 of full scale
        4: begin wd = 48'd1 << 46; e = 24'h7fffff; end                      // the window's sign bit, nothing above: overflow
        5: begin wd = 48'h0000_8000_0000 << 15; e = 24'h7fffff; end         // 2^46+: positive overflow
        6: begin wd = (48'h0000_7fff_ff00 << 15) | 48'h7fff; e = 24'h7fffff; end
        7: begin wd = -(48'd5 << 23); e = 24'hfffffb; end
      endcase
      #1;
      if(i == 6) e = wd[46:23];
      if(wo !== e[23:0]) fail($sformatf("window %0d: %h -> %h, want %h", i, wd, wo, e[23:0]));
    end
    if(!wr || !wv) fail("window handshake");

    if(errors == 0) $display("PASS: align 14/16, clip at 14/16 bits, window");
    else $display("FAIL: %0d errors", errors);
    $finish;
  end

endmodule
