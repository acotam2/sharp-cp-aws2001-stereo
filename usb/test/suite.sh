#!/bin/bash
# All scenarios on simulated speakers, side by side. Takes about a minute. Power cuts stop every
# process at a chosen point; data already written is kept, so this tests the order of steps, not the flash itself.
cd "$(dirname "$0")"; . ./stock.sh; B=$(mktemp -d /tmp/suiteXXXXXX); P=$B/pk; mkdir -p $B/src
cp -r ../src ../tools ../build.sh $B/src/
for v in 1 2 bad; do
  cp -r fakeapp $B/app$v; echo $v > $B/app$v/VERSION; [ $v = bad ] && touch $B/app$v/FAIL
  mkdir $B/src/$v; cp -r $B/src/src $B/src/tools $B/src/build.sh $B/src/$v/; bash $B/src/$v/build.sh $B/app$v >/dev/null
  for m in portable install uninstall; do mkdir -p $P/$v-$m; python3 -m zipfile -e $B/src/$v/dist/stereo-$m.zip $P/$v-$m; done
done
sp() { export R=$B/$1 STICK=$B/$1.img; bash sim.sh new; }
use() { bash sim.sh stick $P/$1; }
go() { bash sim.sh boot ${1:-9}; E=$(grep -v light $R/host/events | tr '\n' ';'); }
is() { case "$E" in $2) echo "ok    $1" ;; *) echo "WRONG $1: got [$E], see $R" ;; esac; }
yes_() { if eval "$2"; then echo "ok    $1"; else echo "WRONG $1 ($R)"; fi; }
rep() { bash sim.sh look; cat $STICK.d/stereo-report*; }

name() { cat $R/host/name; }
stick() { sed -n 's/^WIFI_NAME=//p' $STICK.d/stereo-settings.txt; }
old_stick() { cp -r $P/1-$1 $P/old-$1; echo abcdef123456 > $P/old-$1/stereo/wifi-password.txt; } # as a stick from before names were made up
MADE='^SharpStereo-[BCDFGHJKLMNPQRSTVWXZ2-9]{4}$'
names() { sp nam; use 1-install; go; bash sim.sh look; N=$(name)
  yes_ "first speaker makes a name up, shown on the stick" '[[ $N =~ $MADE ]] && [ "$(stick)" = $N ] && [ "$(cat $R/data/stereo/ap-name)" = $N ]'
  ( export R=$B/nam2 MAC=02:00:00:11:22:33; bash sim.sh new; go; yes_ "second speaker gets the same name" '[ "$(name)" = $N ]'; NOSTICK=1 go; yes_ "also without the stick" '[ "$(name)" = $N ]' )
  bash sim.sh look; rm -rf $STICK.d/lost+found; cp -r $P/2-install/. $STICK.d/; bash sim.sh stick $STICK.d; go; is "update on the same stick" "app 2 leader*"; bash sim.sh look; yes_ "and it keeps the name" '[ "$(name)" = $N ] && [ "$(stick)" = $N ]'
  W=$(cat $R/data/stereo/ap-password)
  use 1-install; go; bash sim.sh look; yes_ "update from another stick keeps the name and shows it" '[ "$(name)" = $N ] && [ "$(stick)" = $N ]'
  yes_ "and the password" '[ ${#W} -ge 8 ] && [ "$(sed -n s/^WIFI_PASSWORD=//p $STICK.d/stereo-settings.txt)" = $W ] && [ "$(cat $R/data/stereo/ap-password)" = $W ]'
  sp nam3; use 1-portable; go; yes_ "another pair gets another name" '[[ $(name) =~ $MADE ]] && [ "$(name)" != $N ]'
  sp nam4; old_stick portable; use old-portable; go; yes_ "a stick from before keeps SharpStereo" '[ "$(name)" = SharpStereo ]'
  sp nam5; use 1-install; go; rm $R/data/stereo/ap-name; use 2-install; go; yes_ "an installed speaker from before keeps SharpStereo" '[ "$(name)" = SharpStereo ]'
  for r in leader follower; do sp nam6$r; cp -r $P/1-portable $P/fix$r; sed -i "s/^ROLE=.*/ROLE=$r/" $P/fix$r/stereo-settings.txt; use fix$r; go; yes_ "two sticks, $r: nothing made up" '[ "$(name)" = SharpStereo ]'; done
  sp nam7; cp -r $P/1-portable $P/own; sed -i 's/^WIFI_NAME=.*/WIFI_NAME=Kuchnia-2 \r/' $P/own/stereo-settings.txt; use own; go; yes_ "a typed name is used" '[ "$(name)" = Kuchnia-2 ]'
  sp nam8; cp -r $P/1-portable $P/bad; sed -i 's/^WIFI_NAME=.*/WIFI_NAME=Mój dom/' $P/bad/stereo-settings.txt; use bad; go 12; is "a name with other signs is refused" "sound fail.wav*"; yes_ "and the report says why" 'rep | grep -q "WIFI_NAME can only"'; }
portable() { sp port; use 1-portable; F=$(cd $R/system && find . -type f | sort | xargs md5sum); go 10
  is "portable starts as leader" "sound ok.wav amp UNMUTE;app 1 leader pass=12 *stereo-app/app;"
  yes_ "portable leaves flash unchanged" '[ "$F" = "$(cd $R/system && find . -type f | sort | xargs md5sum)" ] && [ -z "$(ls -A $R/data)" ]'
  ( export R=$B/port2 MAC=02:00:00:11:22:33; bash sim.sh new; go; is "same stick makes the second speaker follower" "sound ok.wav*;app 1 follower pass=12*" )
  bash sim.sh look; yes_ "settings are saved per speaker" '[ "$(cat $STICK.d/stereo/saved/a1b2c3/settings)" = eq=3 ] && [ "$(cat $STICK.d/stereo/saved/112233/role)" = follower ]'
  go; is "portable again keeps its role" "sound ok*app 1 leader*"
  yes_ "reports have no address or password" '[ -s $STICK.d/stereo-report-leader.txt ] && [ -s $STICK.d/stereo-report-follower.txt ] && ! rep | grep -qiE "a1b2c3|112233|02:00:00|$(sed -n s/^WIFI_PASSWORD=//p $STICK.d/stereo-settings.txt)"'
  yes_ "one password for both" '[ $(rep | grep -c .) -gt 0 ] && grep -qE "^WIFI_PASSWORD=[0-9a-f]{12}$" $STICK.d/stereo-settings.txt && ! grep -rq "$(sed -n s/^WIFI_PASSWORD=//p $STICK.d/stereo-settings.txt)" $STICK.d/stereo-report*'
  W=$(sed -n s/^WIFI_PASSWORD=//p $STICK.d/stereo-settings.txt); rm -rf $STICK.d/lost+found; cp -r $P/2-portable/. $STICK.d/; bash sim.sh stick $STICK.d; go
  is "newer portable on the same stick" "sound ok*app 2 leader pass=12*"; bash sim.sh look
  yes_ "and it keeps password and settings" 'grep -q "^WIFI_PASSWORD=$W$" $STICK.d/stereo-settings.txt && [ -f $STICK.d/stereo/saved/112233/role ]'
  NOSTICK=1 go 5; is "without the stick it is stock" ""; }
install() { sp inst; use 1-install; go
  is "install, then runs" "sound ok.wav*app 1 leader pass=12 tries=1 from /data/*"; yes_ "report says INSTALLED" 'rep | grep -q ^INSTALLED'
  go; is "stick left in: no reinstall" "app 1 leader*from /data*"; yes_ "report says ALREADY" 'rep | grep -q "^ALREADY"'
  NOSTICK=1 go; is "runs without stick" "app 1 leader*"; yes_ "tries is reset" '[ "$(cat $R/data/stereo/tries)" = 0 ]'
  echo mine > $R/data/stereo/config/keepme
  use 2-install; go; is "update" "app 2 leader*"; yes_ "update keeps settings, removes the old version" '[ -f $R/data/stereo/config/keepme ] && [ $(ls -d $R/data/stereo/v-* | wc -l) = 1 ]'
  use bad-install; go 22; is "bad update goes back" "app bad*app stop;sound fail.wav*app 2 leader*"; yes_ "report says so" 'rep | grep -q "^FAILED, went back"'
  NOSTICK=1 go; is "old version still runs after that" "app 2 leader*"
  use 1-portable; go 10; is "portable stick wins over installed" "sound ok.wav*app 1 leader*stereo-app/app;"
  use 1-uninstall; go; is "uninstall" "*sound ok.wav*"; yes_ "nothing is left" '[ -z "$(ls -A $R/data)" ] && [ ! -e $R/system/etc/init.d/S95stereo ] && [ -z "$(ls -A $R/system/etc/init.d | grep new-)" ]'
  NOSTICK=1 go 5; is "stock after uninstall" ""; go; is "uninstall twice is fine" "sound ok.wav*"; }
wrong() { sp fw; echo "#70 other" > $R/host/kver; use 1-install; go 12; is "other firmware is refused" "sound fail.wav*"; yes_ "and untouched" '[ -z "$(ls -A $R/data)" ]'
  sp sub; echo speakertype=Bass > $R/system/etc/ws_spk_cfg.ini; use 1-install; go 12; is "subwoofer is refused" "sound fail.wav*"
  sp dmg; use 1-install; go; cp -r $P/2-install $P/dmg; printf x | dd of=$P/dmg/stereo/app.tar bs=1 seek=4000 conv=notrunc 2>/dev/null
  use dmg; go 16; is "damaged stick: old version runs" "sound fail.wav*app 1 leader*"
  cp -r $P/2-install $P/empty; : > $P/empty/stereo/stick.sh; use empty; go; is "unreadable stick: old version runs" "app 1 leader*"; }
crash() { sp crash; use 1-install; go; for i in 1 2 3; do KILL_AT="^app" NOSTICK=1 go 9; done
  NOSTICK=1 go 12; is "after 3 crashes one stock start" "sound fail.wav*"; NOSTICK=1 go; is "then tries again" "app 1 leader*"
  sp first; use bad-install; go 14; is "first install that fails to start" "sound ok*app bad*app stop;sound fail*speakerd led error;"; }
cut() { sp cut$1$2; [ $1 = upd ] && { use 1-install; go; }; [ $1 = rem ] && { use 1-install; go; }
  case $1 in new) S=1-install W="app 1*" ;; upd) S=2-install W="app 2*" ;; rem) S=1-uninstall ;; esac
  use $S; CUT=$2 KILL_AT="^cut" go; grep -q ^cut $R/host/trace || echo "note  $1 has fewer than $2 writes"; NOSTICK=1 go 8; M=$E
  case "$1 $M" in "new "|"new app 1 leader"*|"upd app 1 leader"*|"upd app 2 leader"*|"rem "|"rem app 1"*) ;; *) echo "WRONG $1 cut at write $2: [$M] ($R)"; return ;; esac
  go; case "$1 $E" in new*app\ 1*|upd*app\ 2*) R2=ok ;; rem*) [ -z "$(ls -A $R/data)" ] && [ ! -e $R/system/etc/init.d/S95stereo ] && R2=ok ;; esac
  [ "$R2" = ok ] && echo "ok    $1 cut at write $2: next start [${M%% leader*}], stick then finishes it" || echo "WRONG $1 cut $2: retry [$E] ($R)"; }

# suite.sh [part]: scenarios, new, upd or rem; no argument runs them all
case ${1:-all} in scenarios|all) portable & install & names & wrong & crash & ;; esac
case ${1:-all} in new|all) for n in $(seq 1 26); do cut new $n & done ;; esac
case ${1:-all} in upd|all) for n in $(seq 1 26); do cut upd $n & done ;; esac
case ${1:-all} in rem|all) for n in 1 2 3 4; do cut rem $n & done ;; esac
wait
echo "logs in $B"
