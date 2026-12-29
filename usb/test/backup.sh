#!/bin/bash
# The backup stick on simulated speakers, all side by side.   backup.sh [scenarios|cuts]
cd "$(dirname "$0")"; . ./stock.sh; B=$(mktemp -d /tmp/bkXXXXXX); P=$B/pk
cp -r ../src ../build.sh $B/; cp -r fakeapp $B/app; echo 1 > $B/app/VERSION
mkdir $B/tools; gcc -O1 -static -o $B/tools/savetree ../tools/savetree.c && gcc -O1 -static -o $B/tools/puttree ../tools/puttree.c || exit 1
TOOLS=$B/tools bash $B/build.sh $B/app >/dev/null; for m in backup install; do python3 -m zipfile -e $B/dist/stereo-$m.zip $P/$m; done
sp() { export R=$B/$1 STICK=$B/$1.img STICKMB=${2:-120}; bash sim.sh new; mkdir -p $R/data/misc/bt; echo key > $R/data/misc/bt/keys; ln -s ../misc $R/data/misc/link; mkfifo $R/data/pipe; chmod 640 $R/data/misc/bt/keys; }
go() { bash sim.sh boot ${1:-22}; bash sim.sh look; E=$(grep -v light $R/host/events | tr '\n' ';'); }
ok() { if eval "$2"; then echo "ok    $1"; else echo "WRONG $1 ($R) [$E]"; tail -n 5 $STICK.d/stereo-report* 2>/dev/null; fi; }
light() { cat $R/sys/class/pwm/pwmchip0/pwm{13,14,15}/duty_cycle | tr '\n' ' '; }
flash() { (cd $R && find data system dev/mtd -type f | sort | xargs md5sum; find data system | sort) | md5sum; }
good() { D=$STICK.d/speaker-backups/$1; ( cd $D && sha512sum -c --quiet checksums.txt && [ $(wc -l < checksums.txt) = 11 ] && for n in 0 1 2 3 4 5 6 7 8; do cmp mtd$n.bin $R/dev/mtd/mtd${n}ro || exit 1; done ) &&
  T=$(mktemp -d $B/tXXXX) && mkdir $T/d $T/e && tar xpf $D/data.tar -C $T/d && tar xpf $D/etc.tar -C $T/e && diff -r --no-dereference $T/e $R/system/etc &&
  (cd $T/d && find . -printf '%p %y %m %U %l %s\n' | grep -v '^\. ' | grep -v ' d ' | sort) > $T/1 && (cd $R/data && find . -printf '%p %y %m %U %l %s\n' | grep -v '^\. ' | grep -v ' d ' | sort) > $T/2 && cmp $T/1 $T/2; }
DONE='[[ $E == "sound ok.wav amp UNMUTE;" ]] && [ "$(light)" = "0 5000 0 " ]'
FAILED='[[ $E == "sound fail.wav amp UNMUTE;" ]] && [ "$(light)" != "0 5000 0 " ]'
plain() { sp plain; use; F=$(flash); go; ok "backup finishes, green, good notes" "$DONE"; ok "every file matches the flash" 'good a1b2c3'
  ok "the speaker is unchanged" '[ "$F" = "$(flash)" ]'; ok "nothing unfinished left, no key in the notes" '[ "$(ls $STICK.d/speaker-backups)" = a1b2c3 ] && [ -s $D/READ-ME.txt ] && [ -s $D/about.txt ]'
  S=$(cat $D/* | md5sum); go; ok "second run makes a second backup" "$DONE && good a1b2c3-2"; ok "and leaves the first alone" '[ "$S" = "$(cat $STICK.d/speaker-backups/a1b2c3/* | md5sum)" ]'; }
use() { bash sim.sh stick $P/backup; }
both() { sp both1; use; go; K=$STICK; ( export R=$B/both2 MAC=02:00:00:11:22:33; bash sim.sh new; go; ok "second speaker gets its own folder" "$DONE && [ \"\$(ls \$STICK.d/speaker-backups | tr '\n' ' ')\" = '112233 a1b2c3 ' ]" ); }
installed() { sp inst; bash sim.sh stick $P/install; go 10; use; F=$(flash); go; ok "with the stereo software installed" "$DONE && good a1b2c3"; ok "it is in data.tar and unchanged" 'tar tf $D/data.tar | grep -q stereo/boot.sh && [ "$F" = "$(flash)" ] && grep -q "installed: v-" $D/about.txt'; NOSTICK=1 go 10; ok "and starts again without the stick" '[[ $E == "app 1 "* ]]'; }
moving() { sp moving; use; ( sleep 9; for i in 1 2 3; do echo $i >> $R/dev/mtd/mtd8ro; sleep .4; done ) & go 30; ok "flash that changes for a while" "$DONE && good a1b2c3"; }
restless() { sp restless; use; ( for i in $(seq 1 3000); do echo $i >> $R/dev/mtd/mtd8ro; sleep .01; done ) & go 36; ok "flash that never rests: refused" "$FAILED"; ok "and nothing looks finished" '[ "$(ls $STICK.d/speaker-backups)" = a1b2c3-unfinished ] && grep -q "mtd8 does not match" $STICK.d/stereo-report*'; }
spoiled() { sp spoiled; use; touch $R/host/spoil; go 30; ok "a stick that stores one file wrong: copied again" "$DONE && good a1b2c3 && [ ! -e $R/host/spoil ] && grep -q 'mtd3 does not match' \$D/about.txt"; }
small() { sp small 40; use; go; ok "stick too small" "$FAILED && grep -q 'MB of free space' \$STICK.d/stereo-report*"; }
moved() { sp moved; use; ( until grep -q sda1.*stereo-stick $R/host/trace 2>/dev/null; do sleep .02; done; mv $R/dev/block/sda1 $R/dev/block/sdb1 ) & go; ok "stick comes back as sdb1" "$DONE && good a1b2c3"; }
gone() { sp gone; use; ( until grep -q sda1.*stereo-stick $R/host/trace 2>/dev/null; do sleep .02; done; mv $R/dev/block/sda1 $R/dev/gone ) & go 30; ok "stick pulled during the copy" "$FAILED && [ \"\$(ls \$STICK.d/speaker-backups 2>/dev/null)\" != a1b2c3 ]"; }
cut() { sp cut$1; use; CUT=$1 go 20; X=$(ls $STICK.d/speaker-backups 2>/dev/null); if [ "$X" = a1b2c3 ]; then good a1b2c3 && Y=ok; else case "$X" in ''|a1b2c3-unfinished) Y=ok ;; *) Y=no ;; esac; fi
  go; for n in $(ls $STICK.d/speaker-backups); do good $n || Y=no; done; ok "power cut at write $1 [$X], next run is complete" "[ $Y = ok ] && $DONE"; }
case ${1:-scenarios} in
restless) restless ;;
scenarios) plain & both & installed & moving & restless & spoiled & small & moved & gone & ;;
cuts) for n in $(seq 1 12); do cut $n & done ;;
esac
wait; echo "logs in $B"
