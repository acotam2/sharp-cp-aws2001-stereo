#!/bin/bash
# The real stereo software (stereo-pair/) in the packages on a simulated speaker, with speakerd compiled
# for this PC. stereod and shairport-sync only exist for ARM, so sound itself is not tested here.
cd "$(dirname "$0")"; . ./stock.sh; SP=${SP:-../../stereo-pair}; B=$(mktemp -d /tmp/realXXXXXX)
cp -r ../src ../tools ../build.sh $B/; cp -r $SP/speaker $B/app; gcc -O1 -w -static -o $B/app/speakerd $SP/src/speakerd/*.c -lm -lpthread 2>/dev/null || exit 1
bash $B/build.sh $B/app | grep built
for m in portable install uninstall; do mkdir $B/$m; python3 -m zipfile -e $B/dist/stereo-$m.zip $B/$m; done
run() { bash sim.sh boot $1; echo "== $2: $(grep -v light $R/host/events | tr '\n' ';')"; }
rep() { bash sim.sh look; sed -n '1,/^--- speaker/p' $STICK.d/stereo-report*; }
( export R=$B/a STICK=$B/a.img; bash sim.sh new; F=$(cd $R/system && find . -type f | sort | xargs md5sum); bash sim.sh stick $B/portable; run 25 portable; rep; ls -l $STICK.d/stereo/saved/*
  cat $R/host/after; [ "$F" = "$(cd $R/system && find . -type f | sort | xargs md5sum)" ] && echo "flash unchanged"; ls -A $R/data ) > $B/1 2>&1 &
( export R=$B/b STICK=$B/b.img; bash sim.sh new; bash sim.sh stick $B/install; run 25 install; rep; cat $R/host/after; ls -l $R/data/stereo $R/data/stereo/config
  NOSTICK=1 run 22 "next start"; cat $R/host/after; cat $R/data/stereo/tries; bash sim.sh stick $B/uninstall; run 12 uninstall; ls -A $R/data; ls $R/system/etc/init.d ) > $B/2 2>&1 &
wait; cat $B/1; echo; cat $B/2; echo "logs in $B"
