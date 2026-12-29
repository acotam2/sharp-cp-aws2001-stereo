#!/bin/bash
# AirPlay from a stand-in iPhone -> shairport-sync (ARM, in qemu) -> stereod pair (PC build), with the shipped airplay.conf.in.
# run.sh NAME INDEX DELAY_MS "play:20 0.02 3 150" ["proxy args"]
#   script (play, pause and skip with seconds), then share of lost packets, seconds between Wi-Fi stalls, longest stall in ms.
#   Runs with different INDEX can go side by side. PY needs numpy.
T=$(cd "$(dirname "$0")"; pwd); TOP=$(cd "$T/../.."; pwd); PY=${PY:-python3}; B=${B:-/tmp/stereod.host}
N=$1 I=$2 D=$3; O=/tmp/airplay-delay/$N; mkdir -p "$O"; P=$((42000+I*20)) R=$((5100+I*10))
E=$((D*2/5)); [ $E -gt 500 ] && E=500; F=$((D*441/10)); [ "$D" -ge 2000 ] && F=0      # as in speakerd/audio.c
cp "$TOP/speaker/shairport-sync" "$O/sps"; chmod +x "$O/sps"
sed -e "s/@NAME@/T$I/; s/@NET@/${NET:-eth0}/; s/@FRAMES@/$F/; s#/tmp/stereo.pipe#$O/pipe#; /run_this_when/d" \
  -e "s/@EARLY@/0.$(printf %03d $E)/; s/^  output_backend/  port = $R; udp_port_base = $((6100+I*20)); udp_port_range = 10;\n&/" "$TOP/speaker/airplay.conf.in" > "$O/ap.conf"
$PY "$TOP/test/netproxy.py" $((P+5)) $P ${5:-1.5 0.8 0.01 0.001 40} & A=$!
"$B" leader port=$P id=$N out=sim:$O/L.raw:40:1 bt=none airplay=$O/pipe mixer= amp=0 verbose=1 2>"$O/L.log" & B1=$!
"$B" follower port=$P id=$N out=sim:$O/R.raw:-30:1 peer=127.0.0.1:$((P+5)) sim_skew=20 sim_offset_ms=5000 mixer= amp=0 verbose=1 2>"$O/R.log" & B2=$!
sleep 1; LD_LIBRARY_PATH= qemu-arm -L "${SYSROOT:-/tmp/sysroot}" "$O/sps" -c "$O/ap.conf" > "$O/sps.log" 2>&1 & Q=$!
sleep 4; $PY "$T/raop.py" $R "$O" $4 > "$O/send.log" 2>&1; sleep .3
kill $B1 $B2 $A $Q 2>/dev/null; wait 2>/dev/null
{ echo "=== $N: $D ms, $4"; cat "$O/send.log"; $PY "$T/look.py" "$O"; $PY "$TOP/test/measure.py" "$O/L.raw" "$O/R.raw" 2 2>/dev/null | head -n 1; tail -n 1 "$O/R.log"; } > "$O/result" 2>&1; cat "$O/result"
