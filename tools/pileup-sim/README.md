# pileup-sim — synthetic CW and RTTY traffic with known truth

The evidence extractor (`src/engine/callev.c`, docs/EXTRACTOR.md) is judged here on traffic whose every
transmission is known: who sent what, when, on which frequency, as a runner or a caller. The method is
**Vojta OK1IAK's**: simulated traffic → his ionospheric channel simulator
[pathsim](https://github.com/bubnikv/pathsim) (AE4JY's PathSim as a command line tool, a Watterson model,
the CCIR 520-2 conditions) → CW v4 → the extractor. RBN, the referee of every real-air bench, is mostly CW
Skimmer agreeing with itself and can no longer resolve a bust rate of 0.3 %; here the truth is exact.

Every result is a **comparison**: `variants.txt` lists the extractor variants (today's balanced first, the
reference), each runs on the same word dump, `sum.py` puts them side by side with McNemar's test on the runner
segments one found and the other did not.

## The chain

| step | what | file |
|---|---|---|
| scene | runners, pileups, tail-enders, CWT runners, ragchews, split pileups, hoppers, QSY — the keying of every station and the truth | `scene.py` |
| render | each station's keying as 8 kHz, 16-bit audio (pathsim's rate) | `ionospotter-pileup-sim render` |
| channel | pathsim a station: its own preset and seed (pathsim fades one channel, so a station is a run) | `run.sh` |
| mix | every faded station at its RF frequency and SNR (key-down over the noise in 500 Hz) + white noise → cf32 IQ + .meta | `ionospotter-pileup-sim mix` |
| decode | `ionospotter-replay` on CW v4, the words dumped (`SKIM_DCW4_WTAP`) | `run.sh` |
| extract | `ionospotter-callev-replay --p` for each variant | `run.sh` |
| verdict | ok / held (a caller spotted as a runner) / bust / recall, latency, pcal calibration, why a runner was missed (v4 read it or not) | `../callev-truth.py` |
| set | the scene set, dev or the locked test, and the summary | `set.sh`, `sum.py` |

## pathsim

Built from github.com/bubnikv/pathsim (b5fa9ae) with two local changes, `pathsim-seed.patch`: `--seed N`
(it called `rand()` unseeded, so every station got the same fading) and the `<cstring>` includes newer
compilers need. Without `--snr` it adds no noise and keeps the level (gain 1): the noise is added once, in
the mix. It assumes 8 kHz audio. hra3 has no cmake:

    git clone https://github.com/bubnikv/pathsim ~/inst/pathsim
    cd ~/inst/pathsim && git apply …/tools/pileup-sim/pathsim-seed.patch
    mkdir -p build && g++ -O2 -std=c++17 -o build/pathsim *.cpp

`run.sh` measures each preset's mean power gain once on a 600-s carrier (`build/preset-gains.tsv`), so a
station keeps its own fading and its mean level is the SNR the scene gave it.

## Is it like the air?

v4's share of clean words (a MASTER.SCP call, CQ/TEST/5NN/TU…) by SNR in 500 Hz, real CQWW 20 m against the
synthetic presets (2026-12-10): real 26 / 44 / 49 / 61 % at 0 / 10 / 20 / 30 dB; midlat-quiet 27 / 35 / 39 /
48; ccir-good 49 / 54 / 55 / 58; ccir-moderate 20 / 32 / 41 / 48. The default mix (ccir-good, midlat-quiet,
ccir-moderate) sits around the real curve; ccir-flutter and midlat-moderate are much harder (a stress scene).

## Use

    cd /var/tmp/skimmer-iq/sim          # a 600-s scene's IQ is 230 MB: not on /tmp
    tools/pileup-sim/set.sh dev         # generate, run, summarise (PARALLEL=4)
    STAGE=extract tools/pileup-sim/set.sh dev     # the variants again on the same dumps
    tools/callev-truth.py dev/contest-0 dev/contest-0/spots-balanced.jsonl --list

The QSY set (F2.5: every runner moves 150–300 Hz once, never within 120 Hz of another runner):

    for i in 0 1 2 3 4 5 6 7; do tools/pileup-sim/scene.py qsy/qc-$i --kind contest --seed $((6001+i)) \
        --runs 8 --activity 1.0 --snr=-3:25 --qsy-frac 1; done
    for i in 0 1 2 3; do tools/pileup-sim/scene.py qsy/qw-$i --kind cwt --seed $((7001+i)) \
        --runs 8 --activity 0.8 --snr=-3:25 --qsy-frac 1; done
    ls -d qsy/*/ | xargs -P 3 -I{} sh -c 'STAGE=render JOBS=2 MIX_THREADS=2 chrt -i 0 tools/pileup-sim/run.sh {}'

The test set (`set.sh test test`: the directory, then the split) has other seeds and the other part of
MASTER.SCP's calls (a hash splits them);
it is run once a candidate. A spent set is never run again: the next one takes other seeds (`SEED=200001 N=10
tools/pileup-sim/set.sh test2 test`, 2026-12-11). Synthetic results tune and stress; they never certify a change alone — the
real-air benches (CQWW, off a contest) stay the gate.

## RTTY (2026-12-12)

`scene.py --mode rtty` writes the same scenes in RTTY (contest, ragchew, split, skip; cwt is CW's): RTTY's
texts ("CQ CQ TEST <r> <r>", "<c> <c>", "DE <c> <c>", "<c> 599 <nr> <nr> <c>", "TU <r> QRZ?"…), each over in
ITA2 (LTRS first, USOS) at 45.45 Bd ± 0.2 %, 1.5 or 2 stop bits, a 165–175 Hz shift, mark before and after.
keys.tsv has a fourth column, the tone's offset from the station's frequency (mark +shift/2, space −shift/2),
and `ionospotter-pileup-sim render` keys an FSK piece with one continuous phase a station. The truth's `hz` is
the MARK (the pair's centre + 85 Hz), as IonoSpotter spots RTTY. `run.sh` reads the mode from scene.json:
DeepRTTY decodes (`SKIM_DRTTY_WTAP`), `ionospotter-callev-replay --rtty` extracts, `variants-rtty.txt` lists the
variants. `MODE=rtty tools/pileup-sim/set.sh dev` makes the set on 20 m's RTTY part.

Is it like the air? `realism.py --scp MASTER.SCP REAL… -- SIM…` puts the clean-word share by SNR side by side.
JARTS 2026's 40 m DeepRTTY words against a first synthetic contest (2026-12-12): real 20 / 42 / 63 / 71 / 75 %
at 5 / 10 / 15 / 20 / 25 dB, synthetic 17 / 39 / 66 / 68 / 54 % — close up to 20 dB.

The real-air RTTY bench is `tools/callev-bench/rttyrun.sh NAME [PRESET] [KNOB=V…]` (JARTS 2026, 40 m, 13
band-hours of DeepRTTY word dumps against the RBN, `rtty_referee.py`) and `rttysum.py` (dev hours and two
holdout sets); balanced reproduces EXTRACTOR.md's RTTY table. An RTTY preset is tuned on the recorded RTTY
contests' datalog (word dumps + the RBN feed), not on one contest alone.

The stations behave as Morse Runner's do; the code is written from that behaviour, not taken from Morse
Runner's sources (MPL-2.0). Morse Runner CE under Wine, its own recording, is the realism check beside it:
there the operator is the only runner, so any other call spotted is a held one.
