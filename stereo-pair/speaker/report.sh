#!/bin/sh
# Writes a tar file with logs and facts about this speaker to its output. Device addresses, network
# names (also those of the neighbours), keys and home IP addresses are taken out.
# Nothing from the stock firmware goes in, so it can be posted publicly.
PROG=$(pwd)
RUN=${RUN:-/tmp/stereo-run} CONFIG_DIR=${CONFIG_DIR:-/tmp/stereo-config}
OUT=$RUN/report
rm -rf "$OUT"
mkdir -p "$OUT" || exit 1
exec 2>>"$RUN/report.log"
# every name to take out: this pair's own (hex in the settings) and all networks heard around it
{ sed -n 's/^\(home_ssid\|ap_name\|name\)=/x /p' "$CONFIG_DIR/settings" "$CONFIG_DIR/settings.bak"
  sed -n 's/^tag=\(.\)/t \1/p' "$CONFIG_DIR/settings"
  sed -n 's/^ssid=/t /p' "$RUN/ap.conf"
  for a in /sys/class/net/*/address; do sed -n '/^00:00:00:00:00:00/d; s/^\(..:..:..:..:..:..\)$/m \1/p' "$a"; done
  [ -f "$RUN/scan.txt" ] && sed 1d "$RUN/scan.txt" | cut -f 5- | sed 's/^/t /'; } > "$OUT/names" 2>/dev/null
# this BusyBox has no "which", "head" or "readlink"
where() { for d in $(echo "$PATH" | sed 's/:/ /g'); do [ -x "$d/$1" ] && { echo "$d/$1"; return 0; }; done; return 1; }
program() { ls -l "/proc/$1/exe" | sed "s/.* -> //"; }
clean() {
  awk -v names="$OUT/names" '
    BEGIN {
      while ((getline l < names) > 0) { v = substr(l, 3); if (l ~ /^x/) add(unhex(v)); else if (l ~ /^m/) address(v); else { add(v); if (index(v, "\\")) add(unescape(v)) } }
      for (i = 2; i <= n; i++) for (k = i; k > 1 && length(s[k]) > length(s[k - 1]); k--) { v = s[k]; s[k] = s[k - 1]; s[k - 1] = v } } # longest first
    function add(v) { if (length(v) > 2 && !(v in seen)) { seen[v] = 1; s[++n] = v } }
    function address(m,  p, a) { split(tolower(m), p, ":"); a = p[1] p[2] p[3] p[4] p[5] p[6]; both(a); both(p[6] p[5] p[4] p[3] p[2] p[1]); both(p[4] p[5] p[6]) } # also written without colons, backwards, or the end only
    function both(v) { add(v); add(toupper(v)) }
    function hex(c) { return index("0123456789abcdef", tolower(c)) - 1 }
    function unhex(x,  i, r) { r = ""; for (i = 1; i < length(x); i += 2) r = r sprintf("%c", hex(substr(x, i, 1)) * 16 + hex(substr(x, i + 1, 1))); return r }
    function unescape(x,  i, r, c) { r = ""
      for (i = 1; i <= length(x); i++) { c = substr(x, i, 1); if (c != "\\") { r = r c; continue }
        c = substr(x, ++i, 1); if (c == "x") { r = r unhex(substr(x, i + 1, 2)); i += 2 } else r = r c } return r }
    function swap(line, what,  i, r) { r = ""; while ((i = index(line, what)) > 0) { r = r substr(line, 1, i - 1) "[network]"; line = substr(line, i + length(what)) } return r line }
    { for (i = 1; i <= n; i++) if (index($0, s[i])) $0 = swap($0, s[i]); print }' |
  sed -e 's/[0-9a-fA-F][0-9a-fA-F]\([:-][0-9a-fA-F][0-9a-fA-F]\)\{5\}/[address]/g' -e 's/[0-9a-fA-F]\{64\}/[key]/g' \
    -e 's/^ssid=.*/ssid=[network]/' -e 's/ssid ".*"/ssid "[network]"/' -e "s/SSID='.*'/SSID='[network]'/" -e 's/\(SSID len [0-9]*, ssid \).*/\1[network]/' \
    -e 's/[0-9a-fA-F]\{8\}\(-[0-9a-fA-F]\{4\}\)\{3\}-[0-9a-fA-F]\{12\}/[id]/g' -e 's/\b[0-9a-fA-F]\{12\}\b/[id]/g' \
    -e 's/\b\(0\|127\|224\|255\|192\.168\.77\)\./\1@@/g' -e 's/\b[0-9]\{1,3\}\.[0-9]\{1,3\}\.[0-9]\{1,3\}\.\([0-9]\{1,3\}\)\b/[ip].\1/g' -e 's/@@/./g' \
    -e 's/\([Ss]harp *[Ss]tereo[- ]\)[0-9A-Za-z]\{4\}\b/\1[pair]/g'
}
show() { echo "=== $*"; "$@" 2>&1; echo; }
for f in speakerd net audio stereod airplay hostapd; do [ -f "$RUN/$f.log" ] && clean < "$RUN/$f.log" > "$OUT/$f.log"; done
for f in led.now supplicant.cmd; do [ -f "$RUN/$f" ] && clean < "$RUN/$f" > "$OUT/$f"; done
{
  show cat /proc/uptime; show cat /proc/meminfo; show ps w; show df; show mount; show netstat -ln; show ifconfig; show route -n
  show cat /proc/bus/input/devices; show cat /proc/asound/cards; show lsmod
  show ls -l /sys/class/leds /sys/class/pwm /sys/class/gpio /sys/class/backlight /dev
  for p in led_manager.bin ui_manager.bin input_manager.bin; do
    n=$(pidof $p) && { show ls -l /proc/${n%% *}/fd; show ls -l /proc/${n%% *}/exe; }
  done
  for g in /sys/class/gpio/gpio[0-9]*; do show cat $g/direction $g/value; done
  for g in /sys/class/pwm/pwmchip0/pwm[0-9]*; do show cat $g/duty_cycle $g/period $g/enable; done
  show ls -l /data
  show cat /proc/sys/kernel/random/entropy_avail
  show wpa_cli -i wlan0 status
  show cat /etc/init.d/a2dp_state /etc/init.d/amp_state /etc/init.d/p2p_state
  echo "=== dmesg"; dmesg | tail -n 300
} | clean > "$OUT/facts.txt"
rm -f "$OUT/names"
cd "$RUN" && "$PROG/speakerd" pack report # this BusyBox tar can only unpack
rm -rf "$OUT"
