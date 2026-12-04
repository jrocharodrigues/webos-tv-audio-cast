#!/bin/sh
# tv-discover — find which ALSA capture device taps the live TV mix.
#
# Run ON THE TV (busybox ash):   sh tv-webos-tv-discover.sh [seconds]
#  1. Start something playing first (Spotify / TV channel / HDMI source).
#  2. It records from EVERY capture device it can find.
#  3. Pull the WAVs to your laptop and listen:
#       scp 'root@<TV_IP>:/tmp/tvcap-*.wav' .
#
# Verdicts are heuristics (size + non-zero byte ratio), not proof — listening wins.

SECS="${1:-5}"
OUT=/tmp
LOG="$OUT/tv-discover.log"
: > "$LOG"

echo "tv-discover: recording ${SECS}s per capture device"
echo "** play something on the TV now; waiting 3s **"
sleep 3

echo "== arecord -l ==" | tee -a "$LOG"
arecord -l 2>&1 | tee -a "$LOG"

echo "== capture devices ==" | tee -a "$LOG"
DEVS=$(arecord -l 2>/dev/null | sed -n 's/card \([0-9]*\):.*device \([0-9]*\):.*/\1 \2/p')

if [ -z "$DEVS" ]; then
  echo "no capture devices found via arecord -l" | tee -a "$LOG"
  exit 1
fi

echo "$DEVS" | while read -r C D; do
  [ -n "$C" ] && [ -n "$D" ] || continue
  F="$OUT/tvcap-${C}-${D}.wav"
  E="$OUT/tvcap-${C}-${D}.err"
  echo "---- hw:$C,$D ----" | tee -a "$LOG"
  arecord -D "hw:$C,$D" -f S16_LE -c 2 -r 48000 -t wav -d "$SECS" "$F" 2>"$E"
  RC=$?
  TOTAL=$(wc -c < "$F" 2>/dev/null || echo 0)
  NZ=$(tr -d '\0' < "$F" 2>/dev/null | wc -c)
  EXPECT=$((48000 * 2 * 2 * SECS + 44))
  RATIO=$(awk -v n="$NZ" -v t="$TOTAL" 'BEGIN { if (t>44) printf "%.2f", (n-44)/(t-44); else print "0.00" }')
  if [ "$RC" -ne 0 ]; then
    echo "  FAILED (rc=$RC): $(head -1 "$E")" | tee -a "$LOG"
  elif [ "$TOTAL" -lt $((EXPECT / 2)) ]; then
    echo "  short file (${TOTAL}B, expected ~${EXPECT}B) — check $(head -1 "$E")" | tee -a "$LOG"
  elif awk -v r="$RATIO" 'BEGIN { exit !(r > 0.1) }'; then
    echo "  LIKELY LIVE AUDIO — ${TOTAL}B, non-zero ratio $RATIO — listen to $F to confirm" | tee -a "$LOG"
  else
    echo "  silence/zeros (ratio $RATIO) — wrong tap or nothing playing" | tee -a "$LOG"
  fi
  # AAC encode tap check: does this device emit ADTS (FF F1 / FF F9)?
  NAME=$(arecord -l 2>/dev/null | grep "device $D:" | head -1)
  if echo "$NAME" | grep -qi "aac"; then
    echo "  AAC device detected — checking for ADTS frames..." | tee -a "$LOG"
    arecord -D "hw:$C,$D" -t raw -d 2 "$OUT/tvcap-aac.raw" 2>/dev/null
    if command -v od >/dev/null 2>&1; then
      HDR=$(head -c 64 "$OUT/tvcap-aac.raw" | od -A n -t x1 2>/dev/null | tr -s ' ')
      if echo "$HDR" | grep -q "ff f1\|ff f9"; then
        echo "  ADTS AAC CONFIRMED — hardware-encoded tap usable, keep $OUT/tvcap-aac.raw" | tee -a "$LOG"
      else
        echo "  no ADTS sync found (first bytes: ${HDR:-none}) — treat as unknown" | tee -a "$LOG"
      fi
    else
      echo "  (no od on this TV — scp $OUT/tvcap-aac.raw and check with xxd for FF F1/FF F9)" | tee -a "$LOG"
    fi
  fi
done

echo "== done ==" | tee -a "$LOG"
echo "Pull the files: scp 'root@<TV_IP>:$OUT/tvcap-*.wav $OUT/tvcap-aac.raw' ."
echo "Set the winner's device number as DEV in /var/lib/webosbrew/init.d/70-webos-tv-audio-cast"
