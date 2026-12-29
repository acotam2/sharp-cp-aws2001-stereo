#!/bin/bash
# run.sh NAME SECONDS PORT "left dac" "right dac" "proxy args" [stereod command...]
N=$1 S=$2 P=$3; L=$4; R=$5; X=$6; shift 6; BIN=("${@:-/tmp/stereod.host}")
D=$(dirname "$0"); O=/tmp/simrun/$N; mkdir -p "$O"
python3 "$D/netproxy.py" $((P+5)) $P $X & A=$!
"${BIN[@]}" leader port=$P id=$N out=sim:$O/L.raw:$L bt=sim airplay=none mixer= amp=0 verbose=1 2>"$O/L.log" & B=$!
"${BIN[@]}" follower port=$P id=$N out=sim:$O/R.raw:$R peer=127.0.0.1:$((P+5)) sim_skew=${SKEW:-35} sim_offset_ms=-98765432 mixer= amp=0 verbose=1 2>"$O/R.log" & C=$!
sleep "$S"; kill $B $C $A; wait $B $C 2>/dev/null
echo "== $N"; python3 "$D/measure.py" "$O/L.raw" "$O/R.raw" ${SKIP:-3}; tail -n1 "$O/L.log"; tail -n1 "$O/R.log"
