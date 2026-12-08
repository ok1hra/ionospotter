`timescale 1 ns / 1 ps

// The fast receivers' block (docs/FASTRX.md, the fast variant).
//
// Each fast receiver r is one DDS on two mixers (IN1, IN2) through the
// shared chain to 48 kHz like a pair of slots; its four channels come out
// of the last half-band as channels CH_BASE + 4r + 2·ant + iq. Here, for
// all NF receivers time-shared:
//   two half-bands 48 → 24 → 12 kHz (fast_hb.vh: 19 and 51 taps, both
//   ≥ 81 dB, 1.23 ms), the combination y = ca·A + cb·B with the weights
//   in the registers (Q4.20, latched at a vector boundary after an apply),
//   and A, B and y of every receiver that is on as tagged words for the
//   packer's ring:
//     byte 7 = 10 rr ss vv (rr the receiver, ss 0 A / 1 B / 2 y, vv the
//     12 kHz vector's bits 1:0), byte 6 = its bits 9:2, bytes 0–5 I, Q
//     (24-bit big-endian, as the slots' words: RF-inverted).
// The samples come in at the stage's unity-gain window (bits LSB+23:LSB,
// saturated), as the packer takes them.
//
// Off is off (Dan, 2026-12-08): a receiver that is off writes nothing into
// the half-bands' delay lines and is skipped in their rounds, and with none
// on the block does nothing at all — no vector starts a round, the BRAMs and
// multipliers stand. One receiver on = its four streams only.
module skr_fast #
(
  parameter integer NF = 4,
  parameter integer CH_W = 6,
  parameter integer CH_BASE = 32,
  parameter integer D_W = 48,
  parameter integer LSB = 23
)
(
  input  wire              aclk,
  input  wire              aresetn,

  input  wire [D_W-1:0]    t3_tdata,     // the last half-band, as the packer sees it
  input  wire              t3_tvalid,
  input  wire [CH_W-1:0]   t3_tuser,

  input  wire [NF-1:0]     en,
  input  wire [NF-1:0]     apply,
  input  wire [256*NF-1:0] regs,         // r's cfg words: 0 its phase increment,
                                         // 1–4 ca I, ca Q, cb I, cb Q (Q4.20 in 32 bits)
  output reg  [63:0]       fw_data,      // the words, to the packer (skr_pack FAST)
  output reg               fw_valid
);

  localparam integer NS = 4 * NF;        // streams: 4r + 2·ant + iq
  localparam integer SW = $clog2(NS);

  // ---- in: the last half-band's fast channels, at unity gain ----

  wire [63:0] full = {{(64-D_W){t3_tdata[D_W-1]}}, t3_tdata};
  wire [63-LSB-23:0] above = full[63:LSB+23];
  wire [23:0] win = (&above | ~|above) ? full[LSB+23:LSB] :
                    above[63-LSB-23] ? 24'h800000 : 24'h7fffff;
  wire [CH_W:0] rel = {1'b0, t3_tuser} - CH_BASE;
  wire in_ours = t3_tvalid & (t3_tuser >= CH_BASE) & (t3_tuser < CH_BASE + NS);

  // the streams of the receivers that are on (4r … 4r + 3 = en[r])
  wire [NS-1:0] smask;
  genvar g;
  generate for(g = 0; g < NS; g = g + 1) begin : sm
    assign smask[g] = en[g / 4];
  end endgenerate

  reg in_we, in_last;
  reg [SW-1:0] in_idx;
  reg signed [23:0] in_data;
  always @(posedge aclk)
  begin
    in_we <= in_ours & aresetn & smask[rel[SW-1:0]];
    in_idx <= rel[SW-1:0];
    in_data <= win;
    in_last <= in_ours & aresetn & (rel[SW-1:0] == NS - 1) & (|en);
  end

  // ---- the two half-bands ----

  wire h1_valid, h1_last, h2_valid, h2_last;
  wire [SW-1:0] h1_idx, h2_idx;
  wire signed [23:0] h1_data, h2_data;

  skr_fast_hb #(.NS(NS), .SW(SW), .DL(5), .WHICH(1), .TAPS(19)) hb1 (
    .aclk(aclk), .aresetn(aresetn), .smask(smask),
    .in_we(in_we), .in_idx(in_idx), .in_data(in_data), .in_last(in_last),
    .out_valid(h1_valid), .out_idx(h1_idx), .out_data(h1_data), .out_last(h1_last));

  skr_fast_hb #(.NS(NS), .SW(SW), .DL(6), .WHICH(2), .TAPS(51)) hb2 (
    .aclk(aclk), .aresetn(aresetn), .smask(smask),
    .in_we(h1_valid), .in_idx(h1_idx), .in_data(h1_data), .in_last(h1_last),
    .out_valid(h2_valid), .out_idx(h2_idx), .out_data(h2_data), .out_last(h2_last));

  // ---- the combination and the words ----

  reg signed [23:0] x [0:NS-1];          // this 12 kHz vector's A I, A Q, B I, B Q a receiver
  always @(posedge aclk)
    if(h2_valid) x[h2_idx] <= h2_data;

  // the weights: the registers as written (shadow), latched per receiver at
  // its next vector after an apply's rising edge, or when it is switched on
  reg [NF-1:0] apply_d, en_d, pend;
  reg signed [24:0] w [0:4*NF-1];
  integer i;
  always @(posedge aclk)
  begin
    apply_d <= apply;
    en_d <= en;
  end

  // the sequencer: per receiver that is on, 8 products, then 3 words
  localparam [2:0] S_IDLE = 0, S_MUL = 1, S_OUT = 2, S_NEXT = 3, S_RND = 4, S_SAT = 5;
  reg [2:0] state;
  reg [1:0] r;                            // the receiver (NF ≤ 4)
  reg [3:0] step;                         // a product 0..7 (+ pipeline)
  reg [9:0] vc;
  reg [1:0] ss;
  reg signed [23:0] ma;
  reg signed [24:0] mb;
  reg signed [48:0] prod0, prod;
  reg p0_valid, p0_neg, p0_q, p_valid, p_neg, p_q;
  reg signed [50:0] t_i, t_q;
  reg signed [50:0] acc_i, acc_q;
  reg signed [23:0] y_i, y_q;
  reg [3:0] mstep;

  // product k of receiver r: k 0..3 → y_I terms, 4..7 → y_Q terms
  //   y_I = caI·aI − caQ·aQ + cbI·bI − cbQ·bQ
  //   y_Q = caI·aQ + caQ·aI + cbI·bQ + cbQ·bI
  function [5:0] term(input [2:0] k);    // {neg, wsel[1:0], xsel[1:0], q}
    case (k)
      3'd0: term = {1'b0, 2'd0, 2'd0, 1'b0};
      3'd1: term = {1'b1, 2'd1, 2'd1, 1'b0};
      3'd2: term = {1'b0, 2'd2, 2'd2, 1'b0};
      3'd3: term = {1'b1, 2'd3, 2'd3, 1'b0};
      3'd4: term = {1'b0, 2'd0, 2'd1, 1'b1};
      3'd5: term = {1'b0, 2'd1, 2'd0, 1'b1};
      3'd6: term = {1'b0, 2'd2, 2'd3, 1'b1};
      default: term = {1'b0, 2'd3, 2'd2, 1'b1};
    endcase
  endfunction


  wire [5:0] tm = term(step[2:0]);

  always @(posedge aclk)
  begin
    if(~aresetn)
    begin
      state <= S_IDLE;
      vc <= 10'd0;
      pend <= {NF{1'b1}};
      fw_valid <= 1'b0;
      p0_valid <= 1'b0;
      p_valid <= 1'b0;
      for(i = 0; i < 4 * NF; i = i + 1) w[i] <= (i % 4 == 0) ? 25'sd1048576 : 25'sd0;
    end
    else
    begin
      pend <= pend | (apply & ~apply_d) | (en & ~en_d);
      fw_valid <= 1'b0;
      // the multiplier's pipeline: operands → product → product (DSP's
      // M and P registers) → accumulate
      p0_valid <= 1'b0;
      prod <= prod0;
      p_valid <= p0_valid;
      p_neg <= p0_neg;
      p_q <= p0_q;
      if(p_valid)
      begin
        if(p_q) acc_q <= p_neg ? acc_q - prod : acc_q + prod;
        else    acc_i <= p_neg ? acc_i - prod : acc_i + prod;
      end
      case (state)
        S_IDLE:
          if(h2_last)
          begin
            r <= 2'd0;
            state <= S_NEXT;
          end
        S_NEXT:
          if(r < NF && en[r])
          begin
            if(pend[r])
            begin
              w[4 * r + 0] <= regs[256 * r + 32 +: 25];
              w[4 * r + 1] <= regs[256 * r + 64 +: 25];
              w[4 * r + 2] <= regs[256 * r + 96 +: 25];
              w[4 * r + 3] <= regs[256 * r + 128 +: 25];
              pend[r] <= 1'b0;
            end
            acc_i <= 51'sd0;
            acc_q <= 51'sd0;
            step <= 4'd0;
            mstep <= 4'd0;
            state <= S_MUL;
          end
          else if(r >= NF - 1)
          begin
            vc <= vc + 1'b1;
            state <= S_IDLE;
          end
          else
            r <= r + 1'b1;
        S_MUL:
        begin
          // issue product step (two cycles: operands, then the multiply)
          if(step < 4'd8)
          begin
            ma <= x[4 * r + tm[2:1]];
            mb <= w[4 * r + tm[4:3]];
            step <= step + 1'b1;
          end
          if(step >= 4'd1 && mstep < 4'd8)
          begin
            prod0 <= ma * mb;
            p0_neg <= term(mstep[2:0]) >> 5;
            p0_q <= term(mstep[2:0]) & 6'd1;
            p0_valid <= 1'b1;
            mstep <= mstep + 1'b1;
          end
          if(mstep == 4'd8 && ~p0_valid && ~p_valid)
            state <= S_RND;
        end
        S_RND:
        begin
          // the last product is in the accumulators now
          t_i <= (acc_i + 51'sd524288) >>> 20;
          t_q <= (acc_q + 51'sd524288) >>> 20;
          state <= S_SAT;
        end
        S_SAT:
        begin
          y_i <= (t_i > 51'sd8388607) ? 24'sh7fffff : (t_i < -51'sd8388608) ? -24'sh800000 : t_i[23:0];
          y_q <= (t_q > 51'sd8388607) ? 24'sh7fffff : (t_q < -51'sd8388608) ? -24'sh800000 : t_q[23:0];
          ss <= 2'd0;
          state <= S_OUT;
        end
        S_OUT:
        begin
          // A, B, y
          fw_valid <= 1'b1;
          case (ss)
            2'd0: fw_data <= word(r, 2'd0, x[4 * r + 0], x[4 * r + 1]);
            2'd1: fw_data <= word(r, 2'd1, x[4 * r + 2], x[4 * r + 3]);
            default: fw_data <= word(r, 2'd2, y_i, y_q);
          endcase
          ss <= ss + 1'b1;
          if(ss == 2'd2)
          begin
            if(r >= NF - 1)
            begin
              vc <= vc + 1'b1;
              state <= S_IDLE;
            end
            else
            begin
              r <= r + 1'b1;
              state <= S_NEXT;
            end
          end
        end
        default: state <= S_IDLE;
      endcase
    end
  end

  function [63:0] word(input [1:0] rr, input [1:0] s, input [23:0] wi, input [23:0] wq);
    word = {2'b10, rr, s, vc[1:0], vc[9:2],
            wq[7:0], wq[15:8], wq[23:16], wi[7:0], wi[15:8], wi[23:16]};
  endfunction

endmodule

// One time-shared half-band ÷2 for NS streams: each vector (NS samples,
// in_last on its last) goes into the streams' delay lines; every second
// vector the outputs of the streams in smask (latched at the round's start)
// are computed, one tap a clock — a stream not in it is passed over in one
// clock without a read — and out_last comes with the last one computed.
module skr_fast_hb #
(
  parameter integer NS = 16,
  parameter integer SW = 4,
  parameter integer DL = 5,               // delay line: 2^DL samples a stream
  parameter integer WHICH = 1,            // 1: HB1 (48 → 24), 2: HB2 (24 → 12)
  parameter integer TAPS = 19             // skr_fast_coef's (filters/fast_hb.py)
)
(
  input  wire              aclk,
  input  wire              aresetn,
  input  wire [NS-1:0]     smask,
  input  wire              in_we,
  input  wire [SW-1:0]     in_idx,
  input  wire signed [23:0] in_data,
  input  wire              in_last,
  output reg               out_valid,
  output reg  [SW-1:0]     out_idx,
  output reg  signed [23:0] out_data,
  output reg               out_last
);


  reg signed [23:0] mem [0:NS*(1<<DL)-1];
  reg [DL-1:0] wpos, base;
  reg phase, busy;
  reg [SW-1:0] s;
  reg [7:0] k;
  reg [NS-1:0] rmask;                     // this round's streams
  reg [SW-1:0] rlast;                     // … the last of them
  reg [SW-1:0] mlast;
  integer q;
  always @(*)
  begin
    mlast = {SW{1'b0}};
    for(q = 0; q < NS; q = q + 1) if(smask[q]) mlast = q;
  end

  // the pipeline: address → read + coefficient → product → accumulate
  reg [SW+DL-1:0] a0;
  reg v0, f0, l0;
  reg [SW-1:0] s0;
  reg [7:0] k0;
  reg signed [23:0] d1;
  reg signed [17:0] c1;
  reg v1, f1, l1;
  reg [SW-1:0] s1;
  reg signed [41:0] p2;
  reg v2, f2, l2;
  reg [SW-1:0] s2;
  reg signed [47:0] acc, t4;
  reg [SW-1:0] s3, s4;
  reg v3, v4;

  wire signed [17:0] c0;
  skr_fast_coef #(.WHICH(WHICH)) rom (.k(k0), .c(c0));
  // the product sign-extended as a signed wire: a concatenation in the
  // ternary below would make the whole sum unsigned (and every negative
  // product huge)
  wire signed [47:0] p2x = p2;
  wire signed [47:0] sum = f2 ? p2x : acc + p2x;

  // the delay lines start at 0 (as the block RAM's power-up contents)
  integer z;
  initial for(z = 0; z < NS * (1 << DL); z = z + 1) mem[z] = 24'sd0;

  always @(posedge aclk)
    if(in_we) mem[{in_idx, wpos}] <= in_data;

  always @(posedge aclk)
  begin
    if(~aresetn)
    begin
      wpos <= {DL{1'b0}};
      phase <= 1'b0;
      busy <= 1'b0;
      v0 <= 1'b0; v1 <= 1'b0; v2 <= 1'b0; v3 <= 1'b0; v4 <= 1'b0;
      out_valid <= 1'b0;
      out_last <= 1'b0;
    end
    else
    begin
      if(in_last)
      begin
        wpos <= wpos + 1'b1;
        phase <= ~phase;
        if(phase && |smask)
        begin
          base <= wpos;                    // the newest sample of every stream
          busy <= 1'b1;
          s <= {SW{1'b0}};
          k <= 8'd0;
          rmask <= smask;
          rlast <= mlast;
        end
      end
      // issue (a stream not in this round: passed over, nothing read)
      v0 <= busy & rmask[s];
      if(busy & ~rmask[s])
      begin
        if(s == NS - 1) busy <= 1'b0;
        s <= s + 1'b1;
      end
      else if(busy)
      begin
        a0 <= {s, base - k[DL-1:0]};
        s0 <= s;
        k0 <= k;
        f0 <= (k == 8'd0);
        l0 <= (k == TAPS - 1);
        if(k == TAPS - 1)
        begin
          k <= 8'd0;
          if(s == NS - 1) busy <= 1'b0;
          s <= s + 1'b1;
        end
        else
          k <= k + 1'b1;
      end
      // read, coefficient
      v1 <= v0; f1 <= f0; l1 <= l0; s1 <= s0;
      d1 <= mem[a0];
      c1 <= c0;
      // multiply
      v2 <= v1; f2 <= f1; l2 <= l1; s2 <= s1;
      p2 <= d1 * c1;
      // accumulate; a stream's last tap: rounded (one clock), saturated
      // and out (the next) — timing: one add a clock
      if(v2) acc <= sum;
      v3 <= v2 & l2;
      s3 <= s2;
      t4 <= (acc + 48'sd65536) >>> 17;
      v4 <= v3;
      s4 <= s3;
      out_valid <= v4;
      out_last <= v4 & (s4 == rlast);
      if(v4)
      begin
        out_idx <= s4;
        out_data <= (t4 > 48'sd8388607) ? 24'sh7fffff : (t4 < -48'sd8388608) ? -24'sh800000 : t4[23:0];
      end
    end
  end


endmodule
