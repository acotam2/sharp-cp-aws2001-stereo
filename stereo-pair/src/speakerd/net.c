/* Which network this speaker is on.
 *
 * net.sh does one job at a time and always ends (a timer kills it otherwise). This file decides
 * what comes next. The rules that keep the web page reachable:
 *  - the leader always ends on a network that works: home Wi-Fi if that is wanted and works,
 *    otherwise its own. While it runs its own only as a stopgap, it tries home Wi-Fi again when
 *    nobody is using it.
 *  - a new home network replaces the saved one only after the speaker got an address from it.
 *  - the follower looks for the leader on every network it knows, forever. */
#include "speakerd.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

network_t networks[48];
int networks_n, net_state, net_fallback, scan_busy;
int64_t networks_at, net_up_at;
char net_ip[16], home_error[24];
__typeof__(wifi_job) wifi_job;

enum { OP_NONE, OP_AP, OP_HOME, OP_TRY, OP_JOIN, OP_CAND, OP_SCAN, OP_PHONES };
static const char *const op_name[] = {"", "own network", "home Wi-Fi", "new home Wi-Fi", "join the first speaker", "new home Wi-Fi", "scan", "phones"};
static int op, op_fd = -1;
static pid_t op_pid;
static char op_out[2048];
static size_t op_len;
static int64_t op_end, plan_at, lost_at, check_at, retry_at, fallback_since, unblock_at, link_by;
static int64_t twin_at; static int twin_check, twin_tries, twin_first;
static int need, home_check, home_tries, retries, own_failed, hunt, hunt_rounds, auto_step;
static uint8_t on_ssid[33]; static int on_len; /* the home network this speaker is on */
static struct { uint8_t ssid[33]; int len; char key[65]; int set; } cand; /* a network that isn't proven yet */

const char *net_interface(void) { return net_state == NET_AP ? "ap0" : "wlan0"; }
int net_fd(void) { return op_fd; }

static void net_changed(void) { audio_network(); mdns_network(); }

static void plan_in(int ms) { need = 1; plan_at = now_ms() + ms; }

static int interface_ip(const char *name, char ip[16]) {
  struct ifaddrs *l, *i;
  int ok = 0;
  if (getifaddrs(&l)) return 0;
  for (i = l; i && !ok; i = i->ifa_next)
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !strcmp(i->ifa_name, name) && (i->ifa_flags & IFF_UP) && (i->ifa_flags & IFF_RUNNING)) {
      struct sockaddr_in *a = (void *)i->ifa_addr;
      ok = a->sin_addr.s_addr != 0;
      if (ok) inet_ntop(AF_INET, &a->sin_addr, ip, 16);
    }
  freeifaddrs(l);
  return ok;
}

static void start(int what) {
  char ssid[80], key[80], apn[60], apk[80], run[280], wait[20], quick[] = "QUICK=1", gentle[] = "GENTLE=1", cmd[12];
  char *argv[] = {"sh", "./net.sh", cmd, NULL}, *env[] = {ssid, key, apn, apk, run, wait, what == OP_TRY || what == OP_CAND ? quick : what == OP_SCAN && playing ? gentle : NULL, NULL};
  const uint8_t *s = S.home_ssid;
  int n = S.home_len;
  const char *k = S.home_key;
  if (what == OP_TRY || what == OP_CAND) { s = cand.ssid; n = cand.len; k = cand.key; }
  if (what == OP_JOIN) { s = (uint8_t *)S.ap_name; n = strlen(S.ap_name); k = S.ap_key; }
  strcpy(ssid, "NET_SSID=");
  to_hex(ssid + 9, s, n);
  snprintf(key, sizeof key, "NET_KEY=%s", k);
  snprintf(apn, sizeof apn, "AP_NAME=%s", S.ap_name);
  snprintf(apk, sizeof apk, "AP_KEY=%s", S.ap_key);
  snprintf(run, sizeof run, "RUN=%s", dir_run);
  snprintf(wait, sizeof wait, "WAIT=%d", what == OP_JOIN || what == OP_CAND || what == OP_TRY ? env_int("JOIN_WAIT", 30) : env_int("HOME_WAIT", 45));
  strcpy(cmd, what == OP_AP ? "ap" : what == OP_SCAN ? "scan" : what == OP_PHONES ? "phones" : "station");
  if (what == OP_HOME || what == OP_TRY || what == OP_CAND) { memcpy(on_ssid, s, n); on_len = n; }
  if (what < OP_SCAN) more_entropy();
  op_len = 0;
  op_pid = spawn(argv, env, &op_fd, "net.log", 1);
  if (op_pid < 0) { op_fd = -1; op_pid = 0; plan_in(5000); return; }
  fcntl(op_fd, F_SETFL, O_NONBLOCK);
  op = what;
  op_end = now_ms() + 90000;
  if (what == OP_SCAN) scan_busy = 1;
  if (what < OP_SCAN) { net_state = NET_BUSY; net_ip[0] = 0; peer_online = leader_reachable = 0; }
  if (what != OP_PHONES) logmsg("network: %s ...", op_name[what]);
}
static void cancel(void) {
  if (!op) return;
  kill(-op_pid, SIGKILL); /* the next job begins by cleaning up */
  close(op_fd);
  op_fd = -1;
  op = OP_NONE; op_pid = 0; scan_busy = home_check = twin_check = 0;
}

static void read_networks(void) {
  char path[300], t[16384], *save;
  snprintf(path, sizeof path, "%s/scan.txt", dir_run);
  if (read_file(path, t, sizeof t) <= 0) return;
  char own[20] = "";
  read_file("/sys/class/net/ap0/address", own, sizeof own);
  own[strcspn(own, "\n")] = 0;
  networks_n = twin_first = 0;
  networks_at = now_ms();
  for (char *l = strtok_r(t, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
    char bssid[20], flags[200], name[133], *o = name;
    int freq, sig, at = 0;
    if (sscanf(l, "%19s %d %d %199[^\t]\t%n", bssid, &freq, &sig, flags, &at) < 4 || !at) continue;
    for (const char *p = l + at; *p && o < name + 32; p++) { /* wpa_cli escapes unusual characters */
      if (*p != '\\') { *o++ = *p; continue; }
      unsigned v;
      p++;
      if (*p == 'x' && sscanf(p + 1, "%2x", &v) == 1) { *o++ = v; p += 2; }
      else if (*p == 'n') *o++ = '\n'; else if (*p == 't') *o++ = '\t'; else if (*p == 'r') *o++ = '\r'; else if (*p == 'e') *o++ = 27;
      else if (*p) *o++ = *p; else break;
    }
    *o = 0;
    if (!name[0] || !valid_utf8(name)) continue;
    if (own[0] && !strcmp(name, S.ap_name) && strcasecmp(bssid, own) < 0) twin_first = 1;
    network_t v = {.signal = sig, .ghz5 = freq > 4000};
    snprintf(v.ssid, sizeof v.ssid, "%s", name);
    v.secure = strstr(flags, "WPA") || strstr(flags, "WEP") || strstr(flags, "SAE") || strstr(flags, "RSN");
    v.usable = !v.secure || strstr(flags, "PSK") != NULL;
    int i = 0;
    while (i < networks_n && strcmp(networks[i].ssid, name)) i++;
    if (i == networks_n) { if (i == 48) continue; networks[networks_n++] = v; }
    else { v.ghz5 |= networks[i].ghz5; v.usable |= networks[i].usable; if (v.signal < networks[i].signal) v.signal = networks[i].signal; networks[i] = v; }
  }
  for (int i = 1; i < networks_n; i++) for (int j = i; j && networks[j].signal > networks[j - 1].signal; j--) { network_t x = networks[j]; networks[j] = networks[j - 1]; networks[j - 1] = x; }
}
static int heard(const uint8_t *ssid, int len) {
  for (int i = 0; i < networks_n; i++) if ((int)strlen(networks[i].ssid) == len && !memcmp(networks[i].ssid, ssid, len)) return 1;
  return 0;
}

/* Two new speakers may both have become the first one, if they decided at the same moment. So a speaker that
 * chose that by itself listens for a twin a few times. The one with the higher address gives way, once. */
static const char *run_file(const char *n) { static char p[300]; snprintf(p, sizeof p, "%s/%s", dir_run, n); return p; }
static int may_have_twin(void) { return role == ROLE_LEADER && !peer_known && !access(run_file("chosen"), F_OK) && access(run_file("twin"), F_OK); }

static void fall_back(void);
static void up(int state, const char *ip) {
  net_state = state;
  net_up_at = now_ms();
  if (state == NET_AP && net_fallback) { retries--; fall_back(); } /* the pause counts from here */
  snprintf(net_ip, sizeof net_ip, "%s", ip);
  lost_at = 0;
  check_at = now_ms() + 3000;
  unblock_at = now_ms() + 20000;
  twin_tries = 0;
  twin_at = state == NET_AP && may_have_twin() ? now_ms() + env_int("TWIN_WAIT", 15) * 1000 : 0;
  logmsg("network: ready");
  net_changed();
}
static void fall_back(void) {
  if (!net_fallback) { net_fallback = 1; fallback_since = now_ms(); retries = 0; }
  int there = strcmp(home_error, "not-found"); /* the router is there but doesn't let us in: no hurry */
  static const int gone[] = {1, 1, 1, 1}, shut[] = {2, 5, 10, 10}, *minutes = NULL;
  minutes = there ? shut : gone;
  retry_at = now_ms() + minutes[retries < 3 ? retries : 3] * (int64_t)env_int("RETRY_MINUTE_MS", 60000);
  retries++;
}
static void next_hunt(void) { hunt++; plan_in(500); }

static void finish(const char *res) {
  int was = op, ok = !strncmp(res, "ok", 2);
  const char *ip = ok && res[2] ? res + 3 : "";
  op = OP_NONE; op_pid = 0;
  read_networks();
  if (was == OP_SCAN && home_check) { /* the own network keeps running while we listen for the router */
    scan_busy = home_check = 0;
    if (!ok || !heard(S.home_ssid, S.home_len)) fall_back();
    else if (!strcmp(home_error, "not-found")) { home_tries = 1; start(OP_HOME); }
    else start(OP_PHONES);
    return;
  }
  if (was == OP_SCAN && twin_check) {
    scan_busy = twin_check = 0;
    if (ok && twin_first && !peer_known) {
      logmsg("another new speaker is the first one, joining it");
      write_file(run_file("twin"), "", 0);
      role_save(ROLE_AUTO); do_restart(0);
    }
    return;
  }
  if (was == OP_SCAN) { scan_busy = 0; if (role == ROLE_AUTO) plan_in(0); return; }
  if (was == OP_PHONES) {
    int others = atoi(ip) - (peer_online ? 1 : 0);
    /* a phone may be on the page, so let it finish; but one that joined by itself must not keep us here */
    if (others > 0 && now_ms() - fallback_since < 30 * (int64_t)env_int("RETRY_MINUTE_MS", 60000)) fall_back();
    else if (!playing) { home_tries = 1; start(OP_HOME); }
    return;
  }
  if (!strcmp(res, "not-found")) { /* it may be there and refuse too fast to be noticed */
    const uint8_t *s = was == OP_JOIN ? (uint8_t *)S.ap_name : was == OP_HOME ? S.home_ssid : cand.ssid;
    if (heard(s, was == OP_JOIN ? (int)strlen(S.ap_name) : was == OP_HOME ? S.home_len : cand.len)) res = "refused";
  }
  if (!ok) logmsg("network: %s failed: %s", op_name[was], res);
  switch (was) {
    case OP_AP:
      if (ok) { own_failed = 0; up(NET_AP, ip); }
      else { net_state = NET_OFF; own_failed++; net_fallback = 0; home_tries = 0; plan_in(home_known() ? 500 : 15000); }
      break;
    case OP_HOME:
      if (role == ROLE_LEADER) {
        if (ok) { net_fallback = 0; home_error[0] = 0; home_tries = 0; up(NET_HOME, ip); break; }
        snprintf(home_error, sizeof home_error, "%s", res);
        net_state = NET_OFF;
        /* after a power cut the speaker is ready long before the router, so try twice at first */
        if (++home_tries >= 2) { home_tries = 0; if (S.mode == MODE_LOCAL) fall_back(); else own_failed = 0; }
        plan_in(500);
        break;
      } /* fall through */
    case OP_JOIN: case OP_CAND:
      if (ok) { up(was == OP_JOIN ? NET_JOINED : NET_HOME, ip); link_by = now_ms() + (hunt_rounds > 2 ? 60000 : env_int("LINK_WAIT", 20) * 1000); }
      else { net_state = NET_OFF; next_hunt(); }
      break;
    case OP_TRY:
      cand.set = 0;
      wifi_job.at = now_ms();
      if (ok) {
        memcpy(S.home_ssid, cand.ssid, sizeof S.home_ssid);
        S.home_len = cand.len;
        strcpy(S.home_key, cand.key);
        S.mode = MODE_LOCAL;
        settings_changed(1);
        wifi_job.state = 2; home_error[0] = 0; net_fallback = 0; home_tries = 0;
        up(NET_HOME, ip);
      } else {
        if (!heard(cand.ssid, cand.len) && !strcmp(res, "refused")) res = "not-found";
        snprintf(wifi_job.error, sizeof wifi_job.error, "%s", res);
        wifi_job.state = 3;
        net_state = NET_OFF;
        led_show("refused", 5000);
        /* if own network was a stopgap, go straight back to it so the page returns quickly */
        plan_in(100);
      }
  }
}
void net_readable(void) {
  ssize_t n;
  char spill[256];
  for (;;) {
    size_t room = sizeof op_out - 1 - op_len;
    n = room ? read(op_fd, op_out + op_len, room) : read(op_fd, spill, sizeof spill);
    if (n <= 0) break;
    if (room) op_len += n;
  }
  if (n < 0) return; /* nothing more yet */
  close(op_fd);
  op_fd = -1;
  op_out[op_len] = 0;
  char *r = strstr(op_out, "RESULT ");
  if (r) r[strcspn(r, "\n")] = 0;
  finish(r ? r + 7 : "stopped");
}

void net_replan(int ms) {
  if (op && op != OP_SCAN && op != OP_PHONES) cancel(); else if (op) cancel();
  net_fallback = 0; home_tries = 0; hunt = 0; hunt_rounds = 0; own_failed = 0; retry_at = 0;
  plan_in(ms);
}
int net_on_home(void) { return net_state == NET_HOME && on_len == S.home_len && !memcmp(on_ssid, S.home_ssid, on_len); }
int net_try(const uint8_t *ssid, int len, const char *key, int ms) {
  memset(&cand, 0, sizeof cand);
  memcpy(cand.ssid, ssid, len);
  cand.len = len; cand.set = 1;
  snprintf(cand.key, sizeof cand.key, "%s", key);
  memset(&wifi_job, 0, sizeof wifi_job);
  wifi_job.state = 1; wifi_job.len = len; wifi_job.at = now_ms();
  memcpy(wifi_job.ssid, ssid, len);
  int fb = net_fallback;
  net_replan(ms);
  net_fallback = fb; /* if this fails, carry on where we were */
  if (fb) fall_back();
  return 0;
}
void net_candidate(const uint8_t *ssid, int len, const char *key) {
  memset(&cand, 0, sizeof cand);
  memcpy(cand.ssid, ssid, len);
  cand.len = len; cand.set = 1;
  snprintf(cand.key, sizeof cand.key, "%s", key);
}
int net_scan(void) { if (op) return op == OP_SCAN ? 0 : -1; start(OP_SCAN); return 0; }

static void plan(void) {
  need = 0;
  if (role == ROLE_AUTO) { /* nobody told us which speaker we are: join the other one if it is there, else be the first */
    if (auto_step++ == 0) start(OP_SCAN);
    else if (auto_step == 2 && heard((uint8_t *)S.ap_name, strlen(S.ap_name))) start(OP_JOIN);
    else { logmsg("no other speaker found, becoming the first one"); write_file(run_file("chosen"), "", 0); role_save(ROLE_LEADER); do_restart(0); }
    return;
  }
  if (role == ROLE_LEADER) {
    if (cand.set) start(OP_TRY);
    else if (S.mode == MODE_LOCAL && !net_fallback && home_known()) start(OP_HOME);
    else if (own_failed && home_known()) start(OP_HOME);
    else start(OP_AP);
    return;
  }
  /* follower */
  int order[2][3] = {{OP_HOME, OP_CAND, OP_JOIN}, {OP_JOIN, OP_HOME, OP_CAND}};
  for (int i = 0; i < 4; i++, hunt++) {
    if (hunt >= 3) { hunt = 0; hunt_rounds++; }
    int o = order[S.mode == MODE_STANDALONE][hunt];
    if ((o == OP_HOME && !home_known()) || (o == OP_CAND && (!cand.set || (cand.len == S.home_len && !memcmp(cand.ssid, S.home_ssid, cand.len) && !strcmp(cand.key, S.home_key))))) continue;
    start(o);
    return;
  }
  plan_in(5000);
}

void net_init(void) {
  uint8_t h[20];
  read_networks();
  sha1(my_id, strlen(my_id), h);
  /* two new speakers switched on together must not both decide at the same moment */
  plan_in(role == ROLE_AUTO ? 1000 + h[0] % 5 * env_int("AUTO_STEP_MS", 14000) : 500);
}
void net_poll(void) {
  int64_t t = now_ms();
  if (op && t > op_end) { int was = op; cancel(); op = was; finish("timeout"); }
  if (unblock_at && t > unblock_at) { /* see unblock() in net.sh; a finished ntpd is not running any more */
    char *argv[] = {"killall", "ntpd", NULL};
    unblock_at = 0;
    spawn(argv, NULL, NULL, NULL, 0);
  }
  if (op) return;
  if (need && t >= plan_at) { plan(); return; }
  if (need) return;
  if (net_state >= NET_HOME && t > check_at) {
    char ip[16] = "", f[300], b[16];
    check_at = t + 3000;
    if (net_state == NET_AP) more_entropy();
    int ok = interface_ip(net_interface(), ip);
    if (ok && net_state == NET_AP) {
      snprintf(f, sizeof f, "%s/hostapd.pid", dir_run);
      ok = read_file(f, b, sizeof b) > 0 && kill(atoi(b), 0) == 0;
    }
    if (ok) {
      lost_at = 0;
      if (strcmp(ip, net_ip)) { snprintf(net_ip, sizeof net_ip, "%s", ip); net_changed(); }
    } else if (!lost_at) lost_at = t;
    else if (t - lost_at > (net_state == NET_HOME ? env_int("LOST_WAIT", 10) * 1000 : 6000)) {
      logmsg("network: connection lost");
      lost_at = 0;
      home_tries = 1; /* it worked before, so one more try is enough */
      net_state = NET_OFF; net_ip[0] = 0;
      plan_in(0);
      return;
    }
  }
  if (twin_at && t > twin_at && !playing) {
    twin_at = ++twin_tries < 4 ? t + 30000 * twin_tries : 0;
    if (net_state == NET_AP && may_have_twin()) { twin_check = 1; start(OP_SCAN); return; }
  }
  if (role == ROLE_LEADER) {
    if (net_fallback && net_state == NET_AP && retry_at && t > retry_at) {
      if (playing) fall_back(); else { home_check = 1; start(OP_SCAN); }
    }
  } else if (net_state >= NET_HOME) {
    if (leader_reachable) {
      link_by = t + env_int("LINK_WAIT", 20) * 1000; hunt_rounds = 0;
      if (role == ROLE_AUTO) { role_save(ROLE_FOLLOWER); do_restart(0); }
    } else if (t > link_by) { if (role == ROLE_AUTO) plan_in(0); else next_hunt(); }
  }
}
void net_stop(void) { cancel(); }
