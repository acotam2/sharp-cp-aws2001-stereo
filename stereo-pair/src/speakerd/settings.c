/* Settings shared by both speakers. The leader's copy counts; the follower keeps a copy of it.
 * File: name=value lines and a checksum, kept twice. A damaged file is ignored and the other is used. */
#include "speakerd.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

settings_t S;
int role, peer_known;
static int64_t save_at;

int home_known(void) { return S.home_len > 0 && S.home_key[0]; }

/* Two pairs near each other must not have the same names. The USB stick makes a Wi-Fi name up once per
 * pair, such as SharpStereo-4F2K, and gives it to both speakers as AP_NAME_DEFAULT. The AirPlay name and
 * the address follow from it: "Sharp Stereo 4F2K" and sharpstereo-4f2k.local. */
static void first_names(settings_t *s) {
  const char *n = getenv("AP_NAME_DEFAULT"), *own;
  strcpy(s->name, "Sharp Stereo");
  strcpy(s->ap_name, "SharpStereo");
  if (!n || !*n || strlen(n) > 32 || strspn(n, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") != strlen(n) || !strcmp(n, "SharpStereo")) return;
  own = !strncmp(n, "SharpStereo-", 12) && n[12] ? n + 12 : n;
  strcpy(s->ap_name, n);
  snprintf(s->name, sizeof s->name, "%s%s", own == n ? "" : "Sharp Stereo ", own);
  for (int i = 0; own[i]; i++) s->tag[i] = tolower((unsigned char)own[i]);
}
void host_name(char out[64], int r) { snprintf(out, 64, "sharpstereo%s%s%s", S.tag[0] ? "-" : "", S.tag, r == ROLE_LEADER ? "" : "-2"); }
void settings_defaults(settings_t *s) {
  memset(s, 0, sizeof *s);
  s->mode = MODE_STANDALONE;
  s->eq_on = 1;
  s->latency_ms = 150;
  s->airplay_ms = 500;
  first_names(s);
  const char *p = getenv("AP_PASSWORD_DEFAULT");
  s->ap_default = !p || strlen(p) < 8 || strlen(p) > 63;
  wifi_key(s->ap_default ? "sharpstereo" : p, s->ap_name, strlen(s->ap_name), s->ap_key);
}
int preset_name_ok(const char *n) {
  if (!n[0] || strlen(n) > PRESET_NAME || !valid_utf8(n)) return 0;
  for (const char *p = n; *p; p++) if ((uint8_t)*p < 0x20 || *p == 0x7f) return 0;
  return 1;
}
int settings_text(const settings_t *s, char *b, size_t max) {
  sbuf o = {0};
  char hex[140];
  uint8_t sum[20];
  sb(&o, "sharpstereo-settings 1\nrev=%u\nmode=%s\neq=%d\ngains=", s->rev, s->mode == MODE_LOCAL ? "local" : "standalone", s->eq_on);
  for (int i = 0; i < BANDS; i++) sb(&o, "%s%d", i ? "," : "", s->gain[i]);
  to_hex(hex, s->name, strlen(s->name));
  sb(&o, "\nbalance=%d\nswap=%d\nlatency=%d\nairplay_delay=%d\nname=%s\n", s->balance, s->swap, s->latency_ms, s->airplay_ms, hex);
  to_hex(hex, s->home_ssid, s->home_len);
  sb(&o, "home_ssid=%s\nhome_key=%s\n", hex, s->home_key);
  to_hex(hex, s->ap_name, strlen(s->ap_name));
  sb(&o, "ap_name=%s\nap_key=%s\nap_default=%d\ntag=%s\n", hex, s->ap_key, s->ap_default, s->tag);
  for (int i = 0; i < s->presets_n; i++) { /* two hex digits for each gain + 10 dB, then the name */
    sb(&o, "preset=");
    for (int k = 0; k < BANDS; k++) sb(&o, "%02x", s->preset[i].gain[k] + 100);
    sb(&o, " %s\n", s->preset[i].name);
  }
  if (!o.p) return -1;
  sha1(o.p, o.n, sum);
  to_hex(hex, sum, 20);
  sb(&o, "sum=%s\n", hex);
  int n = o.n < max ? (int)o.n : -1;
  if (n > 0) memcpy(b, o.p, o.n + 1);
  free(o.p);
  return n;
}
static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int good_key(const char *k) { return strlen(k) == 64 && strspn(k, "0123456789abcdefABCDEF") == 64; }
int settings_read(settings_t *out, const char *text) {
  settings_t s;
  char t[2048], *save, hex[41];
  uint8_t sum[20];
  const char *e = strstr(text, "\nsum=");
  if (strncmp(text, "sharpstereo-settings 1\n", 23) || !e || strlen(text) >= sizeof t || strlen(e) < 46) return -1;
  sha1(text, e + 1 - text, sum);
  to_hex(hex, sum, 20);
  if (strncmp(e + 5, hex, 40)) return -1;
  settings_defaults(&s);
  s.tag[0] = 0; /* files from before 1.1 have none, and those pairs keep their address */
  snprintf(t, sizeof t, "%s", text);
  for (char *l = strtok_r(t, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
    char *v = strchr(l, '='), b[80] = "";
    if (!v) continue;
    *v++ = 0;
    if (!strcmp(l, "rev")) s.rev = strtoul(v, NULL, 10);
    else if (!strcmp(l, "mode")) s.mode = !strcmp(v, "local") ? MODE_LOCAL : MODE_STANDALONE;
    else if (!strcmp(l, "eq")) s.eq_on = !!atoi(v);
    else if (!strcmp(l, "gains")) for (int i = 0; i < BANDS && v; i++) { s.gain[i] = limit(atoi(v), -100, 100); v = strchr(v, ','); if (v) v++; }
    else if (!strcmp(l, "balance")) s.balance = limit(atoi(v), -100, 100);
    else if (!strcmp(l, "swap")) s.swap = !!atoi(v);
    else if (!strcmp(l, "latency")) s.latency_ms = limit(atoi(v), 60, 500);
    else if (!strcmp(l, "airplay_delay")) s.airplay_ms = limit(atoi(v), 300, 2000);
    else if (!strcmp(l, "name") && from_hex(b, v, 64) > 0) snprintf(s.name, sizeof s.name, "%s", b);
    else if (!strcmp(l, "home_ssid")) { int n = from_hex(s.home_ssid, v, 32); s.home_len = n < 0 ? 0 : n; }
    else if (!strcmp(l, "home_key") && (good_key(v) || !strcmp(v, "open"))) snprintf(s.home_key, sizeof s.home_key, "%s", v);
    else if (!strcmp(l, "ap_name") && from_hex(b, v, 32) > 0) snprintf(s.ap_name, sizeof s.ap_name, "%s", b);
    else if (!strcmp(l, "ap_key") && good_key(v)) snprintf(s.ap_key, sizeof s.ap_key, "%s", v);
    else if (!strcmp(l, "tag") && strlen(v) < sizeof s.tag && strspn(v, "abcdefghijklmnopqrstuvwxyz0123456789-") == strlen(v)) strcpy(s.tag, v);
    else if (!strcmp(l, "ap_default")) s.ap_default = !!atoi(v);
    else if (!strcmp(l, "preset") && s.presets_n < PRESETS && strlen(v) > 2 * BANDS && v[2 * BANDS] == ' ' && preset_name_ok(v + 2 * BANDS + 1)) {
      preset_t *p = &s.preset[s.presets_n];
      uint8_t g[BANDS];
      v[2 * BANDS] = 0;
      if (from_hex(g, v, BANDS) != BANDS) continue;
      for (int k = 0; k < BANDS; k++) p->gain[k] = limit(g[k] - 100, -100, 100);
      strcpy(p->name, v + 2 * BANDS + 1);
      s.presets_n++;
    }
  }
  if (s.mode == MODE_LOCAL && !(s.home_len && s.home_key[0])) s.mode = MODE_STANDALONE; /* never wait for a network that isn't set */
  *out = s;
  return 0;
}
static void path(char *b, size_t n, const char *f) { snprintf(b, n, "%s/%s", dir_conf, f); }
static void save(void);
void settings_load(void) {
  static const char *const files[] = {"settings", "settings.bak", "settings.tmp"};
  char p[300], t[2048];
  settings_defaults(&S);
  int i;
  for (i = 0; i < 3; i++) {
    path(p, sizeof p, files[i]);
    int n = read_file(p, t, sizeof t);
    if (n > 0 && !settings_read(&S, t)) break;
    if (n >= 0) logmsg("%s is damaged, ignoring it", files[i]);
  }
  if (i == 1 || i == 2) save();
  logmsg(i < 3 ? "settings loaded from %s, change %u" : "no saved settings, starting fresh", files[i % 3], S.rev);
  path(p, sizeof p, "role");
  read_file(p, t, sizeof t);
  role = !strncmp(t, "leader", 6) ? ROLE_LEADER : !strncmp(t, "follower", 8) ? ROLE_FOLLOWER : ROLE_AUTO;
  if (role == ROLE_AUTO) {
    const char *d = getenv("ROLE_DEFAULT");
    if (d && !strcmp(d, "leader")) role_save(ROLE_LEADER);
    if (d && !strcmp(d, "follower")) role_save(ROLE_FOLLOWER);
  }
  path(p, sizeof p, "peer");
  peer_known = read_file(p, t, sizeof t) > 0;
}
static void save(void) {
  char p[300], t[2048], old[2048];
  save_at = 0;
  int n = settings_text(&S, t, sizeof t);
  path(p, sizeof p, "settings");
  int on = read_file(p, old, sizeof old);
  if (on == n && !memcmp(old, t, n)) return;
  if (save_file(p, t, n)) return;
  path(p, sizeof p, "settings.bak"); /* one after the other, so one of them is always whole */
  save_file(p, t, n);
}
void settings_changed(int soon) {
  S.rev++;
  if (soon) save();
  else save_at = now_ms() + 3000; /* one write for a whole drag of a slider */
}
void settings_store(const settings_t *s) { S = *s; save_at = now_ms() + 3000; }
void settings_poll(int flush) { if (save_at && (flush || now_ms() >= save_at)) save(); }
void role_save(int r) {
  char p[300];
  role = r;
  path(p, sizeof p, "role");
  if (r == ROLE_AUTO) unlink(p);
  else save_file(p, r == ROLE_LEADER ? "leader\n" : "follower\n", r == ROLE_LEADER ? 7 : 9);
}
void peer_known_save(int v) {
  char p[300];
  if (v == peer_known) return;
  peer_known = v;
  path(p, sizeof p, "peer");
  if (v) save_file(p, "yes\n", 4); else unlink(p);
}
