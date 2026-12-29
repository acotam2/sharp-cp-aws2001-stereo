#include "speakerd.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

const char *version = "0";
static volatile sig_atomic_t quit;
static int64_t exit_at;
static void on_signal(int n) { (void)n; quit = 1; }

int do_mode(int mode) {
  if (mode == MODE_LOCAL && !home_known()) { led_show("nohome", 2400); return -1; }
  if (mode == S.mode && !(mode == MODE_LOCAL && net_fallback)) return 0;
  logmsg("switching to %s mode", mode == MODE_LOCAL ? "local" : "standalone");
  if (mode != S.mode) { S.mode = mode; settings_changed(1); peer_push(); }
  net_replan(1500); /* let the answer reach the phone first */
  return 0;
}
/* ---- Bluetooth. The stock player reads one command at a time from its pipe:
 *   PAIRING       lets the phone go and is visible to every phone for 2 minutes
 *   STOPPAIR      no phone can see or reach this speaker; a connected phone stays connected
 *   STOPCONNECT   the same, and lets the phone go
 *   STARTCONNECT  phones that know this speaker can connect again (the state after power-on)
 * The second speaker hides while it has the first one, so that phones only find the first. */
int phone_stuck;
static int64_t release_at, sent_at, wanted_at, hide_at, leader_at;
static const char *wanted; /* command still to be sent */
static int hidden;
static int player_is(const char *state) { /* IDLE, PAIRING or CONNECTED, written by the stock player */
  char b[24] = "";
  const char *p = getenv("STATE");
  return read_file(p ? p : "/etc/init.d/a2dp_state", b, sizeof b) > 0 && !strncmp(b, state, strlen(state));
}
static int phone_connected(void) { return player_is("CONNECTED"); }
static int player_say(const char *cmd) {
  char b[20];
  const char *p = getenv("BT_FIFO");
  int n = snprintf(b, sizeof b, "%s\n", cmd), f = open(p ? p : "/data/bt_a2dp_fifo", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
  if (f < 0) return 0; /* it is busy with the last command, or not running */
  int ok = write(f, b, n) == n;
  close(f);
  return ok;
}
static void hidden_file(char p[300]) { snprintf(p, 300, "%s/bt-hidden", dir_run); }
static void set_hidden(int on) { /* the file is for stop.sh and for a restart of this program */
  char p[300];
  hidden_file(p);
  if (on) write_file(p, "", 0); else unlink(p);
  if (on != hidden) logmsg(on ? "Bluetooth: hidden, phones use the first speaker" : "Bluetooth: phones can connect to this speaker");
  hidden = on;
}
static int bt_show(void) { /* make this speaker reachable again before the stock software takes over */
  char p[300];
  hidden_file(p);
  if (access(p, F_OK)) return 0;
  for (int i = 0; i < 20; i++) {
    if (player_say("STARTCONNECT")) { unlink(p); return 0; }
    usleep(100000);
  }
  return 1;
}
void do_pairing(void) {
  int was = phone_connected();
  led_show("pairing", 5000);
  if (role == ROLE_FOLLOWER && leader_reachable) return; /* the first speaker does it */
  logmsg("Bluetooth: %s, looking for a new one", was ? "letting the phone go" : "no phone is connected");
  wanted = "PAIRING";
  wanted_at = now_ms();
  release_at = was ? wanted_at + 6000 : 0;
  phone_stuck = 0;
}
static void bt_poll(void) {
  static int64_t at;
  int64_t t = now_ms();
  if (t < at) return;
  at = t + 200;
  if (release_at && t > release_at) {
    release_at = 0;
    phone_stuck = phone_connected();
    logmsg(phone_stuck ? "Bluetooth: the phone is still connected" : "Bluetooth: the phone is gone");
  } else if (phone_stuck && !phone_connected()) phone_stuck = 0;
  if (!hidden && player_is("PAIRING")) led_show("pairing", 1000); /* as long as phones can find it */
  if (t - sent_at < 1500) return; /* two commands at once would be read as one */
  if (wanted) {
    if (player_say(wanted)) { wanted = NULL; sent_at = t; if (hidden) set_hidden(0); }
    else if (t - wanted_at > 5000) { wanted = NULL; logmsg("Bluetooth: the player doesn't listen"); }
    return;
  }
  if (role == ROLE_FOLLOWER && leader_reachable) leader_at = t;
  /* stay hidden through short gaps, such as both speakers changing networks */
  if (role == ROLE_FOLLOWER && leader_at && (leader_reachable || (hidden && t - leader_at < env_int("SHOW_WAIT", 180) * 1000))) {
    if (audio_preparing()) return; /* audio.sh pretends for a moment that a phone is connected */
    int phone = phone_connected();
    /* repeat it now and then, in case the player was started again */
    if ((!hidden || phone || t > hide_at) && player_say(phone ? "STOPCONNECT" : "STOPPAIR")) {
      if (phone) logmsg("Bluetooth: letting go of a phone that connected to the second speaker");
      sent_at = t + (phone ? 4000 : 0); /* it takes a moment to disconnect */
      hide_at = t + (phone ? 6000 : 60000); /* the player may open up again when a phone leaves */
      set_hidden(1);
    }
  } else if (hidden && player_say("STARTCONNECT")) { sent_at = t; set_hidden(0); }
}
void do_reset(void) { /* back to a network everybody can join; the sound settings stay */
  settings_t d;
  settings_defaults(&d);
  logmsg("network settings reset");
  d.rev = S.rev; d.eq_on = S.eq_on; d.balance = S.balance; d.swap = S.swap; d.latency_ms = S.latency_ms; d.airplay_ms = S.airplay_ms;
  memcpy(d.gain, S.gain, sizeof d.gain); memcpy(d.name, S.name, sizeof d.name);
  d.presets_n = S.presets_n; memcpy(d.preset, S.preset, sizeof d.preset);
  S = d;
  settings_changed(1);
  peer_push();
  led_show("reset", 3000);
  if (role != ROLE_LEADER) { role_save(ROLE_AUTO); do_restart(1000); return; }
  net_replan(1500);
}
void do_restart(int ms) { settings_poll(1); exit_at = now_ms() + ms + 1; }
void leader_event(const char *k) {
  if (!strcmp(k, "mode")) { if (net_state == NET_BUSY && wifi_job.state == 1) wifi_job.state = 0; do_mode(S.mode == MODE_LOCAL ? MODE_STANDALONE : MODE_LOCAL); }
  else if (!strcmp(k, "pairing")) do_pairing();
  else if (!strcmp(k, "reset")) do_reset();
}

static int health(void) {
  char p[300], b[200] = "";
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  struct timeval tv = {3, 0};
  snprintf(p, sizeof p, "%s/port", dir_run);
  if (read_file(p, b, sizeof b) <= 0) return 1;
  a.sin_port = htons(atoi(b));
  int s = socket(AF_INET, SOCK_STREAM, 0);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  if (connect(s, (void *)&a, sizeof a)) return 1;
  const char *q = "GET /api/v1/info HTTP/1.1\r\nHost: localhost\r\n\r\n";
  if (send(s, q, strlen(q), 0) < 0) return 1;
  memset(b, 0, sizeof b);
  return recv(s, b, sizeof b - 1, 0) > 0 && strstr(b, " 200 ") ? 0 : 1;
}
static void folder(char *out, size_t n, const char *env, const char *otherwise) {
  const char *v = getenv(env);
  snprintf(out, n, "%s", v && *v ? v : otherwise);
  mkdir(out, 0700);
}
int main(int argc, char **argv) {
  static char ver[24];
  char p[300], b[64];
  ssize_t n = readlink("/proc/self/exe", dir_prog, sizeof dir_prog - 1);
  if (getenv("PROG_DIR")) snprintf(dir_prog, sizeof dir_prog, "%s", getenv("PROG_DIR"));
  else if (n > 0) { dir_prog[n] = 0; *strrchr(dir_prog, '/') = 0; }
  folder(dir_run, sizeof dir_run, "RUN", "/tmp/stereo-run");
  folder(dir_conf, sizeof dir_conf, "CONFIG_DIR", "/tmp/stereo-config");
  if (argc > 1 && !strcmp(argv[1], "health")) return health();
  if (argc > 1 && !strcmp(argv[1], "bluetooth-on")) return bt_show();
  if (argc > 2 && !strcmp(argv[1], "led")) return led_command(argv[2]);
  if (argc > 2 && !strcmp(argv[1], "rerun")) return rerun(argv[2]);
  if (argc > 2 && !strcmp(argv[1], "pack")) return pack(argv[2]);
  if (argc > 1) { fprintf(stderr, "usage: speakerd [health | bluetooth-on | pack FOLDER | led busy|done|error|off]\n"); return 2; }

  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, on_signal);
  signal(SIGINT, on_signal);
  snprintf(p, sizeof p, "%s/VERSION", dir_prog);
  read_file(p, ver, sizeof ver);
  ver[strcspn(ver, " \r\n\"\\")] = 0;
  if (ver[0]) version = ver;
  if (getenv("SPEAKER_ID")) snprintf(b, sizeof b, "%s", getenv("SPEAKER_ID"));
  else if (read_file("/sys/class/net/wlan0/address", b, sizeof b) <= 0) random_bytes(b, 16), b[16] = 0;
  uint8_t h[20];
  sha1(b, strlen(b), h);
  to_hex(my_id, h, 6);

  settings_load();
  { char h[300]; hidden_file(h); hidden = !access(h, F_OK); leader_at = hidden ? now_ms() : 0; }
  logmsg("version %s, %s", version, role == ROLE_LEADER ? "first speaker" : role == ROLE_FOLLOWER ? "second speaker" : "role not decided");
  if (http_open()) return 1;
  led_init();
  button_init();
  peer_open();
  audio_init();
  net_init();
  int64_t telnet_at = 0;
  while (!quit && !(exit_at && now_ms() >= exit_at)) {
    struct pollfd f[40];
    int k = 0, own;
#define WATCH(fd) if ((fd) >= 0) f[k++] = (struct pollfd){fd, POLLIN, 0}
    WATCH(net_fd()); WATCH(peer_fd()); WATCH(audio_fd()); WATCH(button_fd()); WATCH(mdns_fd());
    own = k;
    k += http_fds(f + k, 40 - k);
    poll(f, k, 50);
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) audio_reaped(pid, WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
    for (int i = 0; i < own; i++) {
      if (!f[i].revents) continue;
      if (f[i].fd == net_fd()) net_readable();
      else if (f[i].fd == peer_fd()) peer_readable();
      else if (f[i].fd == audio_fd()) audio_readable();
      else if (f[i].fd == button_fd()) button_readable();
      else if (f[i].fd == mdns_fd()) mdns_readable();
    }
    http_ready(f + own, k - own);
    net_poll(); peer_poll(); audio_poll(); button_poll(); mdns_poll(); led_poll(); http_poll();
    settings_poll(0);
    bt_poll();
    if (now_ms() >= telnet_at) { /* root has no password, so telnet must not be open on a network */
      char *a[] = {"killall", "telnetd", NULL};
      telnet_at = now_ms() + 60000;
      if (!env_int("KEEP_TELNET", 0)) spawn(a, NULL, NULL, NULL, 0);
    }
  }
  settings_poll(1);
  if (!exit_at) bt_show(); /* a restart takes over the state instead */
  net_stop();
  audio_stop();
  for (int i = 0; i < 40 && waitpid(-1, NULL, WNOHANG) >= 0; i++) usleep(50000);
  return 0;
}
