#!/bin/sh
# run.sh SCENEDIR — a scene (scene.py's output) through the whole chain:
#   render → pathsim a station (its preset, its seed) → mix → IQ (cf32)
#   → ionospotter-replay on CW v4 — or DeepRTTY for an RTTY scene (scene.py
#   --mode rtty) — (the word dump) → ionospotter-callev-replay
#   (the spots, with p/pcal/reads) → tools/callev-truth.py (the verdict).
# Vojta OK1IAK's method (docs/EXTRACTOR.md, "Synthetic truth").
#
# Environment:
#   BUILD    the build dir (default: the worktree's builddir)
#   PATHSIM  pathsim with --seed (tools/pileup-sim/README.md)
#   VARIANTS a file of extractor variants, a line each: NAME PRESET [KNOB=V…]
#            (default tools/pileup-sim/variants.txt: today's balanced beside
#            the new one — every synthetic result is a comparison; an RTTY
#            scene: variants-rtty.txt)
#   STAGE    from where to (re)start: render | pathsim | mix | decode | extract | score
#   JOBS     parallel pathsim runs (2)
#   MIX_THREADS  the mix's threads (4; the file is the same on any number)
#   SKIM_DCW4_WORKERS  v4's workers in the decode (2)
#   KEEP_WAV the stations' WAVs kept after the mix
#   Beside a live IonoSpotter: chrt -i 0 (SCHED_IDLE), as set.sh does.
set -eu
D=$(cd "$1" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
BUILD=${BUILD:-$HERE/../../builddir}
PATHSIM=${PATHSIM:-$HOME/inst/pathsim/build/pathsim}
MODE=$(python3 -c "import json;print(json.load(open('$1/scene.json')).get('mode','cw'))")
if [ "$MODE" = rtty ]; then VARIANTS=${VARIANTS:-$HERE/variants-rtty.txt}; RFLAG=--rtty
else VARIANTS=${VARIANTS:-$HERE/variants.txt}; RFLAG=; fi
STAGE=${STAGE:-render}
JOBS=${JOBS:-2}
# beside a live IonoSpotter: v4's pool is half the CPUs unless told (2026-12-10:
# 5 scenes × 16 workers at nice 19 cost the live service blocks within 30 s)
export SKIM_DCW4_WORKERS=${SKIM_DCW4_WORKERS:-2}
SIM=$BUILD/ionospotter-pileup-sim
SCP=$(python3 -c "import json;print(json.load(open('$D/scene.json'))['scp'])")
CENTER=$(python3 -c "import json;print(int(json.load(open('$D/scene.json'))['center']))")
RATE=$(python3 -c "import json;print(json.load(open('$D/scene.json'))['rate'])")
START=$(python3 -c "import json;print(int(json.load(open('$D/scene.json'))['start_unix']))")
SEED=$(python3 -c "import json;print(json.load(open('$D/scene.json'))['seed'])")
stamp() { echo "$1 $(date +%s.%N) $(cut -d" " -f16-17 /proc/$$/stat)" >> "$D/stages.txt"; }
stage_at() { # true while STAGE is at or before $1
  for s in render pathsim mix decode extract score; do
    [ "$s" = "$STAGE" ] && return 0
    [ "$s" = "$1" ] && return 1
  done
}

# Each preset's mean power gain, measured once on a 600-s carrier (cached
# beside pathsim): a station keeps its fading, its mean level is its SNR.
GAINS=$(dirname "$PATHSIM")/preset-gains.tsv
if [ ! -s "$GAINS" ]; then
  T=$(mktemp -d)
  printf '#dur 600\n1\tCAL\t0\t1000\t0\t0\tdirect\t1\n' > "$T/st.tsv"
  printf '1\t0\t600\n' > "$T/k.tsv"
  "$SIM" render "$T/k.tsv" "$T/st.tsv" "$T"
  for p in direct ccir-good ccir-moderate ccir-poor ccir-doppler ccir-flutter \
           midlat-quiet midlat-moderate midlat-disturbed lowlat-quiet lowlat-moderate \
           highlat-quiet highlat-moderate highlat-disturbed; do
    q=$p; [ "$p" = lowlat-quiet ] && q=lowlat-queit   # pathsim's spelling
    "$PATHSIM" --$q --seed 7 "$T/s1.wav" "$T/o.wav" >/dev/null
    printf '%s\t%s\n' "$p" "$("$SIM" power "$T/s1.wav" "$T/o.wav")" >> "$GAINS"
  done
  rm -rf "$T"
fi

W=$D/wav
export W PATHSIM
if stage_at render; then stamp render
  rm -rf "$W"
  "$SIM" render "$D/keys.tsv" "$D/stations.tsv" "$W"
fi
if stage_at pathsim; then stamp pathsim
  # one run a station: its own preset and seed (pathsim fades one channel); the seed mod 2^32 —
  # pathsim's cxxopts took a larger one wrapped, and refused some (30100100001)
  awk -F'\t' '!/^#/ {print $1, $7, $8}' "$D/stations.tsv" |
    xargs -P "$JOBS" -n 3 sh -c '
      q=$1; [ "$1" = lowlat-quiet ] && q=lowlat-queit
      [ -f "$W/s$0.wav" ] || exit 0          # never keyed (render writes no file)
      if [ "$1" = direct ]; then cp "$W/s$0.wav" "$W/s$0.ps.wav"
      else "$PATHSIM" --$q --seed $(($2 % 4294967296)) "$W/s$0.wav" "$W/s$0.ps.wav" >/dev/null || exit 255; fi'
fi
if stage_at mix; then stamp mix
  # the preset's gain into column 6
  awk -F'\t' -v OFS='\t' 'NR==FNR {g[$1]=$2; next} /^#/ {print; next} {$6=g[$7]+0; print}' \
    "$GAINS" "$D/stations.tsv" > "$D/stations.mix.tsv"
  "$SIM" mix "$D/stations.mix.tsv" "$W" "$D/iq.cf32" "$RATE" "$CENTER" "$START" "$SEED"
  [ -n "${KEEP_WAV:-}" ] || rm -rf "$W"    # ~10 MB a station twice: not kept
fi
if stage_at decode; then stamp decode
  # CW v4 (DeepRTTY) inline (SYNC), the words dumped as the live pipeline hands them over
  rm -f "$D/words.wtap" "$D/words.wtap.map"
  if [ "$MODE" = rtty ]; then
    SKIM_MODE=rtty SKIM_RTTY_ENGINE=deep SKIM_EXTRACT_RTTY=current SKIM_DRTTY_WTAP="$D/words.wtap" \
      "$BUILD/ionospotter-replay" "$D/iq.cf32" > "$D/replay.log" 2>&1
  else
    SKIM_CW_ENGINE=v4 SKIM_EXTRACT=current SKIM_DCW4_WTAP="$D/words.wtap" \
      "$BUILD/ionospotter-replay" "$D/iq.cf32" > "$D/replay.log" 2>&1
  fi
fi
if stage_at extract; then stamp extract
  grep -v '^#' "$VARIANTS" | while read -r name preset knobs; do
    [ -n "$name" ] || continue
    k=""; for kv in $knobs; do k="$k --knob $kv"; done
    # shellcheck disable=SC2086
    "$BUILD/ionospotter-callev-replay" $RFLAG --preset "$preset" --scp "$SCP" --p $k "$D" \
      > "$D/spots-$name.jsonl" 2> "$D/callev-$name.log"
  done
fi
grep -v '^#' "$VARIANTS" | while read -r name preset knobs; do
  [ -n "$name" ] || continue
  python3 "$HERE/../callev-truth.py" "$D" "$D/spots-$name.jsonl" --json > "$D/truth-$name.json"
done
stamp end
