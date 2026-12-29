/* The two speakers' control link: small UDP messages, encrypted and signed with the key of the
 * SharpStereo network, which both have. The follower says hello every second; the leader answers.
 *   follower -> leader  H id version rev counter session [event number kind]
 *   leader -> follower  A id version counter session        (counter copied from the hello)
 *                       S counter <settings text>           (counter copied, or 0 when pushed)
 *                       C ssid key                          (a home network that is being tried)
 *                       I                                   (blink) */
#include "speakerd.h"
#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int peer_online, leader_reachable;
char peer_ip[16], peer_version[24], peer_id[13], my_id[13];
uint32_t peer_rev;
static int s = -1;
static struct sockaddr_in peer;
static int64_t seen, hello_at;
static uint32_t counter, session, ev_no, ev_seen;
static char ev_kind[12], old_key[65];
static int64_t ev_until, old_until;
static char key_now[65];

int peer_missing(void) { return role == ROLE_LEADER && peer_known && !peer_online && net_state >= NET_HOME && now_ms() - net_up_at > env_int("MISSING_WAIT", 60) * 1000; }
int peer_fd(void) { return s; }
void peer_open(void) {
  int one = 1;
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(env_int("PEER_PORT", 47810))};
  s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
  if (bind(s, (void *)&a, sizeof a) < 0) logmsg("cannot open the link between the speakers");
  random_bytes(&session, 4);
  session |= 1;
  random_bytes(&ev_no, 4);
  strcpy(key_now, S.ap_key);
}
static void say(const char *key, const struct sockaddr_in *to, const char *text) {
  uint8_t b[1400];
  int n = seal(key, text, b, sizeof b);
  if (n > 0) sendto(s, b, n, 0, (const void *)to, sizeof *to);
}
static void send_settings(const char *key, uint32_t echo) {
  char t[1360];
  int k = sprintf(t, "S %u ", echo);
  if (settings_text(&S, t + k, sizeof t - k) > 0) say(key, &peer, t);
}
static void key_check(void) { /* the key changed: understand the old one until the follower has the new one */
  if (!strcmp(key_now, S.ap_key)) return;
  strcpy(old_key, key_now);
  old_until = now_ms() + 10 * 60000;
  strcpy(key_now, S.ap_key);
}
void peer_push(void) {
  if (role != ROLE_LEADER || !peer_online) { key_check(); return; }
  const char *k = strcmp(key_now, S.ap_key) ? key_now : S.ap_key;
  for (int i = 0; i < 3; i++) { send_settings(k, 0); usleep(20000); }
  key_check();
}
void peer_push_candidate(const uint8_t *ssid, int len, const char *key) {
  char t[160], h[70];
  to_hex(h, ssid, len);
  snprintf(t, sizeof t, "C %s %s", h, key);
  if (peer_online) for (int i = 0; i < 3; i++) { say(S.ap_key, &peer, t); usleep(20000); }
}
void peer_identify(void) { if (peer_online) for (int i = 0; i < 2; i++) say(S.ap_key, &peer, "I"); }
void peer_event(const char *kind) {
  ev_no++;
  snprintf(ev_kind, sizeof ev_kind, "%s", kind);
  ev_until = now_ms() + 5000;
  hello_at = 0;
}

static void adopt(const char *text) {
  settings_t n;
  if (settings_read(&n, text) || (int32_t)(n.rev - S.rev) <= 0) return;
  int keep_now = strcmp(n.home_key, S.home_key) || n.home_len != S.home_len || memcmp(n.home_ssid, S.home_ssid, sizeof n.home_ssid);
  int move = n.mode != S.mode || strcmp(n.ap_key, S.ap_key) || strcmp(n.ap_name, S.ap_name);
  logmsg("settings change %u received", n.rev);
  settings_store(&n);
  key_check();
  if (move || keep_now) settings_poll(1);
  if (n.mode == MODE_LOCAL && net_on_home()) move = 0; /* got here first, while the leader was trying it */
  if (move) net_replan(n.mode == MODE_STANDALONE ? 6000 : 1500); /* give the leader time to switch */
}
void peer_readable(void) {
  uint8_t b[1500];
  char t[1500], id[13], ver[24], kind[12];
  struct sockaddr_in from;
  socklen_t fl = sizeof from;
  ssize_t n;
  while ((n = recvfrom(s, b, sizeof b, 0, (void *)&from, &fl)) > 0) {
    const char *key = S.ap_key;
    if (net_state < NET_HOME) continue; /* late mail from the network we just left doesn't mean the other speaker is here */
    if (unseal(key, b, n, t, sizeof t) < 0) {
      if (!old_until || unseal(key = old_key, b, n, t, sizeof t) < 0) continue;
    }
    uint32_t rev, cnt, ses, eno;
    if (role == ROLE_LEADER) {
      int got = sscanf(t, "H %12s %23s %u %u %u %u %11s", id, ver, &rev, &cnt, &ses, &eno, kind);
      if (got < 5 || !strcmp(id, my_id)) continue;
      if (ses == session) { /* an old recording of a hello has another session number */
        if (!peer_online) { logmsg("second speaker connected"); peer_known_save(1); }
        peer_online = 1; seen = now_ms(); peer_rev = rev; strcpy(peer_id, id); strcpy(peer_version, ver);
        peer = from;
        inet_ntop(AF_INET, &from.sin_addr, peer_ip, sizeof peer_ip);
      }
      if ((int32_t)(rev - S.rev) > 0 && ses == session) { S.rev = rev; settings_changed(0); } /* our file was restored from an older one */
      char a[80];
      snprintf(a, sizeof a, "A %s %s %u %u", my_id, version, cnt, session);
      say(key, &from, a);
      if (rev != S.rev && ses == session) send_settings(key, cnt);
      if (got == 7 && ses == session && eno != ev_seen) { ev_seen = eno; leader_event(kind); }
      continue;
    }
    if (sscanf(t, "A %12s %23s %u %u", id, ver, &cnt, &ses) == 4) {
      if (cnt != counter && cnt != counter - 1) continue;
      if (!leader_reachable) logmsg("found the first speaker");
      if (ses != session) hello_at = 0; /* answer at once with the right session */
      session = ses;
      int moved = peer.sin_addr.s_addr != from.sin_addr.s_addr;
      peer = from;
      inet_ntop(AF_INET, &from.sin_addr, peer_ip, sizeof peer_ip);
      strcpy(peer_id, id); strcpy(peer_version, ver);
      seen = now_ms();
      if (!leader_reachable || moved) { leader_reachable = peer_online = 1; audio_network(); }
    } else if (!strncmp(t, "S ", 2)) {
      char *p = strchr(t + 2, ' ');
      if (p) adopt(p + 1);
    } else if (!strncmp(t, "C ", 2)) {
      char h[70], k[70];
      uint8_t ssid[33];
      int len;
      if (sscanf(t, "C %69s %69s", h, k) == 2 && (len = from_hex(ssid, h, 32)) > 0 && strlen(k) <= 64) net_candidate(ssid, len, k);
    } else if (!strcmp(t, "I")) led_show("identify", 4000);
  }
}
void peer_poll(void) {
  int64_t t = now_ms();
  if (old_until && t > old_until) old_until = 0;
  if (peer_online && t - seen > 8000) {
    logmsg(role == ROLE_LEADER ? "second speaker is gone" : "lost the first speaker");
    peer_online = leader_reachable = 0;
  }
  if (role == ROLE_LEADER || net_state < NET_HOME || t < hello_at) return;
  hello_at = t + 1000;
  char m[160];
  int n = snprintf(m, sizeof m, "H %s %s %u %u %u", my_id, version, S.rev, ++counter, session);
  if (t < ev_until) snprintf(m + n, sizeof m - n, " %u %s", ev_no, ev_kind);
  struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(env_int("PEER_PORT", 47810))};
  if (leader_reachable) to = peer;
  else if (net_state == NET_JOINED) to.sin_addr.s_addr = inet_addr("192.168.77.1");
  else to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  say(S.ap_key, &to, m);
  if (!leader_reachable && old_until) say(old_key, &to, m);
}
