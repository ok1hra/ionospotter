# How CW contacts sound on one frequency, and what goes wrong

A reference for the extractor's decision layer (2026-12-11, Dan: "research how CW QSOs go and what errors and
collisions happen, and take the decisions over"). Sources are linked; **[inference]** marks our own reasoning.

## Who owns the frequency — by QSO type

| type | what is heard | where the owner's call is |
|---|---|---|
| contest run (CQWW) | `DL0ZZZ TEST` / `G6XXX` / `G6XXX 599013` / `599010` / `TU DL0ZZZ TEST` — the caller sends only its own call, never DE or the runner's call; cut numbers (`5NNTT1`) ([IARU manual](https://arrl.org/files/file/Get%20Licensed/1-Eth-operating-IARU-ENGLISH-version3-2010.pdf), [CQP guide](https://www.cqp.org/files/CA_operators_guide_to_CQP_2023.pdf)) | after CQ/TEST, and in the closing `TU <call>` — about once a QSO; every other call in the runner's overs is the partner's |
| partial call | runner `ON4X 59001`, caller `ON4XXX ON4XXX 59012` (IARU) | — |
| sprint (NA Sprint) | `N6TR K7GM 154 RICK NC` / `K7GM 122 TREE OR N6TR`; the one who called CQ must QSY ≥ 1 kHz after the QSO, the answering station inherits the frequency ([NCJ rules](https://ncjweb.com/Sprint-Rules.pdf)) | changes with every QSO by design |
| CWT / SKCC | `CQ CWT <call>`, name + number; SKCC: straight keys and bugs, hand spacing ([CWops](https://cwops.org/cwops-tests/)) | after CQ CWT / CQ SKCC |
| ragchew | `QRL? … CQ CQ CQ DE EI0HQ EI0HQ EI0HQ K`; overs `4U1UN DE EI0HQ … KN`; POTA/SOTA overs are `BK` with no calls ([morsecode.world](https://morsecode.world/qso-formats.html)) | after DE, 2–4× in the CQ and at every over's end |
| DXpedition split | the DX sends `<caller> 5NN`, `TU`, `UP`, its call only now and then; the callers are on another frequency (IARU §III.1.7) | rarely sent; the callers' window has no owner at all **[inference]** |
| QRL? | asks if the frequency is used; a bare `QRL`/`C`/dit = yes ([ARRL guidelines](https://www.arrl.org/hf-contesting-guidelines)) | a sign a new owner may come |

One side heard only (skip zone): the runner side is CQ → `<partner> exch` → `TU <owner>`; the caller side is a bare
call and a bare exchange, never a CQ.

## Collisions

- Nobody owns a frequency; the other station may be there unheard (ARRL). Two CQ loops can interleave; a strong
  station may CQ over a DX it does not hear (audit a002: EB5BSI over 4L0CR — RBN spotted both).
- Callers spotted as runners are RBN's own unsolved problem; a new call on a busy runner's frequency right after its
  QSO is probably a caller or a bust ([N4ZR 2012](http://reversebeacon.blogspot.com/2012/04/some-thoughts-on-accuracy.html)).
- Callers zero-beat the runner (IARU §II.9.23) — they land in its own channel.
- Corrections: the runner's first copy of a caller may be wrong and corrected before the TU; only the last version
  is the call **[inference]** (CQP, ARRL).
- QSY: a runner moves; RBN ignores the same call on the same frequency for 10 min, ≥ 300 Hz is a new one
  ([RBN](https://reversebeacon.net/pages/How+to+get+spotted+by+the+RBN+44)).
- QSB / PTT can cut the first dit: E4ZR for N4ZR ([RBN blog 2013](http://reversebeacon.blogspot.com/2013/)).
- A bulletin or net names many calls none of which is on the air (audit a076: F5IYJ in F8UFT's QSL list).

## Decoding errors

- One dit more or less: H/5, S/H, B/6, V/4, Z/7; first or last element lost: J/1, C/Y, P/J, W/J, W/P
  ([N0HFF](https://qsl.net/w5sf/n0hff_morse_article/c17.htm)).
- Spacing: letters glued or split. RBN's TK/TW busts are "CWT" + call; RN4ZR is "R N4ZR"
  ([RBN CQWW 2023](https://reversebeacon.net/pages/Update+-+CQWW+2023+51)). Measured in the 12-03 audit: HA3GU
  keyed `HA3` tight → H3GU/HJ3GU; YU7KW → A7KW (`YU` = `-.--..-`); YT3T after DE → DE03T; SA6NAN's `NA` tight
  reads `X` — but that operator also really sends SA6XN.
- Noise and spurs give dit-heavy calls (EI5I, ES5I) (N6EV, RBN blog 2013).
- CW Skimmer: CQ/DE/TEST keywords tell a runner from an S&P station; the number of repeats needed before a spot
  grows as the call is less plausible — watch list 1, pattern file 2–3, unknown 2–5 at Normal
  ([RBN 2021](https://reversebeacon.blogspot.com/2021)). One skimmer is ~99 % right; CQWW 2011 probable busts per
  skimmer 0.85–1.9 % ([N6TV](https://www.kkn.net/~n6tv/N6TV_Dayton_2012_Using_the_RBN.pdf)).

## Rules a listener can use

1. Keyword position decides the owner (after CQ/TEST/UP/DE, after TU/QSL, last in an over).
2. The owner repeats across QSOs with different partners; partners appear once or twice and vanish.
3. A call read once is not a call: wait for the second read when a Morse neighbour of it (one element, one
   space) is also being read nearby — the audit's two model busts (E74R → E74A, NX6T → RX6MY) were SCP calls
   read once, beaten by their true form within seconds.
4. A partner's call echoed back confirms it; a corrected version replaces the first.
5. Wait instead of spotting: one side heard with no CQ/TEST/TU/DE; two interleaved CQ loops; a split pileup's
   window; a new call right after a runner's TU; a call 1 edit from a confirmed one nearby; hand-sent spacing.

## The referee for disputed spots

`tools/pileup-sim/nn/listen.py IQ --hz F --utc T [--call X] [--words DIR] [--brief 60] [--out P]` takes a spot
apart from the air: the carriers on the frequency, an independent classical decode per carrier (marks against a
running floor, dit fitted per transmission), v4's words as turns, every reading within 2 edits of the call from
both decoders, and a spectrogram (P.png). With the day's RBN file it settled all 80 items of audit 1.
