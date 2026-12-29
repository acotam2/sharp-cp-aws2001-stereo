#!/bin/bash
# The restore stick on simulated speakers, with a backup made by the backup stick.
#   restore.sh [scenarios | cuts FROM TO]   there are 22 changes to cut at
cd "$(dirname "$0")"; . ./stock.sh; B=$(mktemp -d /tmp/rsXXXXXX); P=$B/pk; export STICKMB=120
cp -r ../src ../build.sh $B/; cp -r fakeapp $B/app; echo 1 > $B/app/VERSION; mkdir $B/tools
gcc -O1 -static -o $B/tools/savetree ../tools/savetree.c && gcc -O1 -static -DTESTCUT -o $B/tools/puttree ../tools/puttree.c || exit 1
TOOLS=$B/tools bash $B/build.sh $B/app >/dev/null; for m in backup restore install uninstall; do python3 -m zipfile -e $B/dist/stereo-$m.zip $P/$m; done
go() { bash sim.sh boot ${1:-16}; bash sim.sh look; HK=$(grep -c hook $R/host/events); E=$(grep -v 'light\|hook' $R/host/events | tr '\n' ';'); }
ok() { if eval "$2"; then echo "ok    $1"; else echo "WRONG $1 ($R) [$E]"; tail -n 6 $STICK.d/stereo-report* 2>/dev/null; fi; }
light() { cat $R/sys/class/pwm/pwmchip0/pwm{13,14,15}/duty_cycle | tr '\n' ' '; }
tree() { (cd $R && find data system/etc ! -name '*_state' -printf '%p %y %m %U %G %l\n' | sort; find data system/etc -type f ! -name '*_state' | sort | xargs -d '\n' md5sum) | md5sum; }
why() { grep -q "$1" $STICK.d/stereo-report*; }
say_ok='[[ $E == "sound ok.wav amp UNMUTE;" ]] && case "$(light)" in "0 5000 0 "|"0 0 5000 ") true ;; *) false ;; esac'
refused='[[ $E == "sound fail.wav amp UNMUTE;" ]] && [ "$(tree)" = "$T" ]'
export R=$B/base STICK=$B/base.img; bash sim.sh new
mkdir -p $R/data/misc/bt "$R/data/with space"; echo key > $R/data/misc/bt/keys; chmod 640 $R/data/misc/bt/keys; chown 1000:1001 $R/data/misc/bt/keys; ln -s ../misc $R/data/misc/link; mkfifo $R/data/pipe
echo x > "$R/data/with space/a b"; touch $R/data/empty; echo net=1 > $R/system/etc/wpa.conf; echo y > $R/system/etc/--dereference; chmod 4755 $R/system/etc/--dereference
for f in passwd profile init.d/rcS; do echo $f > $R/system/etc/$f; done
bash sim.sh stick $P/backup; WANT=$(tree); go 16; ok "backup made" '[[ $E == "sound ok.wav amp UNMUTE;" ]] && [ "$(tree)" = "$WANT" ]'; cp -r $STICK.d $B/bk; rm -r $B/bk/lost+found
sp() { export R=$B/$1 STICK=$B/$1.img; cp -a $B/base $R; }
order() { rm -rf $B/${1}-s; cp -r $B/bk $B/$1-s; cp -r $P/restore/. $B/$1-s/; sed -i "s/^RESTORE=.*/RESTORE=$2/" $B/$1-s/stereo-restore.txt; }
stick() { bash sim.sh stick $B/$1-s; }
mess() { mkdir -p $R/data/stereo/v-1/app $R/system/etc/init.d; echo s > $R/data/stereo/v-1/app/start.sh; ln -s /system/bin $R/data/stereo/bin; printf '#!/bin/sh\necho hook >> /host/events\n' > $R/system/etc/init.d/S95stereo; chmod 755 $R/system/etc/init.d/S95stereo
  echo other > $R/data/misc/bt/keys; echo net=2 > $R/system/etc/wpa.conf; rm $R/data/empty $R/data/misc/link $R/data/pipe; mkdir $R/data/empty; echo q > $R/data/empty/q; chmod 600 $R/system/etc/passwd; echo z > $R/data/misc/link; rm -r "$R/data/with space"; }
full() { sp full; bash sim.sh stick $P/install; go 9; ok "speaker has the stereo software" '[ -x $R/data/stereo/boot.sh ] && [ "$(tree)" != "$WANT" ]'; order full a1b2c3; stick full; go
  ok "it is gone and all is as in the backup" "$say_ok"' && [ "$(tree)" = "$WANT" ]'; ok "the name is out of the order" 'grep -q "^RESTORE= *$" $STICK.d/stereo-restore.txt && why "^RESTORED"'
  echo later > $R/data/new; go 8; ok "stick left in: nothing happens again, no sound" '[ -z "$E" ] && [ -e $R/data/new ]'
  bash sim.sh look; rm -rf $STICK.d/lost+found; cp -r $P/install/. $STICK.d/; bash sim.sh stick $STICK.d; go 9; ok "the same stick can install again" '[ -x $R/data/stereo/boot.sh ] && [[ $E == *"app 1 leader"* ]]'; }
messy() { sp messy; mess; order messy '112233, A1B2C3\r'; stick messy; go; ok "every kind of change is undone" "$say_ok"' && [ "$(tree)" = "$WANT" ]'; ok "the other speaker's name stays" 'grep -q "^RESTORE=112233 *$" $STICK.d/stereo-restore.txt'; }
same() { sp same; order same a1b2c3; stick same; go; ok "nothing to change" "$say_ok"' && [ "$(tree)" = "$WANT" ] && ! why "^replaced\|^added\|^removed"'; }
with() { sp with; bash sim.sh stick $P/install; go 9; H=$(tree); cp $STICK $B/x.img; bash sim.sh stick $P/backup; go; rm -r $B/bk2 2>/dev/null; cp -r $STICK.d $B/bk2; rm -r $B/bk2/lost+found
  bash sim.sh stick $P/uninstall; go 9; cp -r $P/restore/. $B/bk2/; sed -i 's/^RESTORE=.*/RESTORE=a1b2c3/' $B/bk2/stereo-restore.txt; bash sim.sh stick $B/bk2; go; ok "a backup with the stereo software brings it back" "$say_ok"' && [ "$(tree)" = "$H" ]'; NOSTICK=1 go 9; ok "and it starts" '[[ $E == "app 1 "* ]]'; }
no() { # name, order, reason, what to do to the stick
  sp $1; mess; T=$(tree); order $1 "$2"; ( cd $B/$1-s; eval "$4" ); stick $1; go 14; ok "refused: $3" "$refused"' && why "$3" && why "Nothing was changed"' | sed "s/\$3/$3/"; }
D=speaker-backups/a1b2c3
nos1() { no n1 "" "name a backup" : & no n2 112233 "name a backup" : & no n3 a1b2c3 "another speaker" "sed -i 's/^Backup of speaker a1b2c3/Backup of speaker 112233/' $D/about.txt" & no n4 a1b2c3 "data.tar is damaged" "printf x | dd of=$D/data.tar bs=1 seek=700 conv=notrunc 2>/dev/null" & }
nos2() { no n5 a1b2c3 "etc.tar is damaged" "truncate -s -512 $D/etc.tar" & no n6 a1b2c3-3 "missing or not complete" : & no n7 a1b2c3 "another firmware" "sed -i 's/Oct 20/Oct 21/' $D/about.txt" & no n8 "a1b2c3 a1b2c3-2" "names two" : & no n9 a1b2c3 "missing or not complete" "rm $D/checksums.txt" & }
gone() { sp gone; mess; order gone a1b2c3; stick gone; ( until grep -q 'remount\|states/p2p' $R/host/trace 2>/dev/null; do sleep .02; done; mv $R/dev/block/sda1 $R/dev/gone ) & go; ok "stick pulled while it works: finished from memory" "$say_ok"' && [ "$(tree)" = "$WANT" ]'
  go; ok "next start with the stick only clears the order" "$say_ok"' && [ "$(tree)" = "$WANT" ] && grep -q "^RESTORE= *$" $STICK.d/stereo-restore.txt'; }
cut() { sp cut$1; mess; order cut$1 a1b2c3; stick cut$1; echo $1 > $R/host/cutop; go 12; L=$([ -e $R/host/cutop ] && echo "not reached" || echo cut); H=$([ -e $R/system/etc/init.d/S95stereo ] && echo yes || echo no); rm -f $R/host/cutop; C=$(tree)
  if [ "$L" != cut ]; then go 8; ok "change $1 is past the end: done at the first start, silent at the second" '[ -z "$E" ] && [ "$C" = "$WANT" ] && [ "$(tree)" = "$WANT" ]'; return; fi
  NOSTICK=1 go 5; X=$E; [ $HK = 0 ] || X=hook; go 14; ok "power cut at change $1 ($L), then a start without the stick, then finished" "$say_ok"' && [ "$(tree)" = "$WANT" ] && [ $H = no ] && [ -z "$X" ]'; }
rm -f $R/host/trace
case ${1:-scenarios} in
scenarios) full & messy & same & with & gone & nos1; wait; nos2 ;;
cuts) for n in $(seq $2 $3); do cut $n & done ;;
esac
wait; echo "logs in $B"
