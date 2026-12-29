#!/bin/bash
# End to end: AirPlay sender -> shairport-sync (ARM) -> stereod pair (ARM). The Bluetooth stand-in plays before and after.
T=$(cd "$(dirname "$0")"; pwd); O=/tmp/e2e; cd $O; chmod +x stereod shairport-sync volume.sh; rm -f *.raw *.log
export LD_LIBRARY_PATH=; Q="qemu-arm -L /tmp/sysroot"
python3 $T/netproxy.py 41405 41400 1.5 0.8 0.01 0.001 40 & A=$!
$Q ./stereod leader port=41400 id=e out=sim:L.raw:60:1 bt=sim airplay=/tmp/stereo.pipe mixer= amp=0 verbose=1 2>L.log & B=$!
$Q ./stereod follower port=41400 id=e out=sim:R.raw:-45:1 peer=127.0.0.1:41405 sim_skew=20 sim_offset_ms=5000 mixer= amp=0 verbose=1 2>R.log & C=$!
sleep 1; (ulimit -s 1024; exec $Q ./shairport-sync -c $O/airplay.conf -v) > sps.log 2>&1 & S=$!
sleep 6; timeout 40 /tmp/zv/bin/python send.py 25 > send.log 2>&1; sleep 8; kill $B $C $A $S; wait 2>/dev/null
for f in L R sps send vol; do echo "-- $f"; tail -n 9 $f.log; done
python3 $T/measure.py L.raw R.raw 2
