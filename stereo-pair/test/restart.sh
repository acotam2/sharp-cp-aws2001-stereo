#!/bin/bash
# Kill and restart each side; both must come back in sync by themselves.
D=$(cd "$(dirname "$0")"; pwd); O=/tmp/simrun/restart; mkdir -p $O; rm -f $O/*; B=${1:-/tmp/stereod.host}
python3 $D/netproxy.py 41505 41500 1.5 0.8 0.01 0.001 40 & A=$!
l(){ $B leader port=41500 id=r out=sim:$O/L$1.raw:60:1 bt=sim airplay=none mixer= amp=0 2>>$O/L.log & L=$!; }
f(){ $B follower port=41500 id=r out=sim:$O/R$1.raw:-45:1 peer=127.0.0.1:41505 sim_offset_ms=777 mixer= amp=0 2>>$O/R.log & F=$!; }
l 1; f 1; sleep 10; kill -9 $F; sleep 4; f 2; sleep 14; kill -9 $L; sleep 1; l 2; sleep 14; kill $L $F $A; wait 2>/dev/null
cat $O/L.log; echo --; cat $O/R.log
echo "after follower restart:"; python3 $D/measure.py $O/L1.raw $O/R2.raw 2; echo "after leader restart:"; python3 $D/measure.py $O/L2.raw $O/R2.raw 3
