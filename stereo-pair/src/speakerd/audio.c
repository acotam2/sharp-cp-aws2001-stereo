/* Starts and watches the sound programs: stereod on both speakers, shairport-sync on the leader. */
#include "speakerd.h"
#include <arpa/inet.h>
#include <sched.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

int playing, audio_error, audio_no_bt;
enum { A_PREPARE, A_RUN };
static int stage, prepare_ok = -1;
static int64_t prepare_at, tell_at, trim_at;
static pid_t prepare_pid;
typedef struct { const char *name; pid_t pid; int64_t started, again; int wait, stopping; } prog_t;
static prog_t engine = {.name = "stereod"}, airplay = {.name = "shairport-sync"};
static char engine_peer[40], airplay_net[80];
static int s = -1;

#define MAGIC 0x53505231u
typedef struct __attribute__((packed)) { /* same as in stereod.c */
  uint32_t magic, id; uint8_t type, flags; int16_t volume; uint32_t seq, epoch, first, rate; int64_t t1, t2, t3; uint16_t n;
} hdr_t;
typedef struct __attribute__((packed)) { hdr_t h; int16_t on, gain[BANDS], balance, swap, latency_ms; } dsp_t;
static uint32_t hash(const char *p) { uint32_t h = 2166136261u; while (*p) h = (h ^ (uint8_t)*p++) * 16777619u; return h; }

static void to_engine(const void *p, size_t n) {
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(role == ROLE_LEADER ? 47800 : 47801), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  sendto(s, p, n, 0, (void *)&a, sizeof a);
}
void audio_settings(void) {
  if (role != ROLE_LEADER || s < 0) return; /* the leader's stereod passes them on */
  dsp_t d = {.h = {.magic = MAGIC, .id = hash("stereo"), .type = 6}, .on = S.eq_on, .balance = S.balance, .swap = S.swap, .latency_ms = S.latency_ms};
  for (int i = 0; i < BANDS; i++) d.gain[i] = S.gain[i];
  to_engine(&d, sizeof d);
}
int audio_fd(void) { return s; }
int audio_preparing(void) { return prepare_pid != 0; }
void audio_readable(void) {
  hdr_t h;
  while (recv(s, &h, sizeof h, 0) == sizeof h) if (h.magic == MAGIC && h.type == 7) playing = h.flags;
}

static void stop(prog_t *p) { if (p->pid && !p->stopping) { kill(p->pid, SIGTERM); p->stopping = 1; } }
static void ran(prog_t *p, pid_t pid) {
  p->pid = pid > 0 ? pid : 0;
  p->started = now_ms();
  p->stopping = 0;
}
static void start_engine(void) {
  char exe[] = "./stereod", id[] = "id=stereo", ap[] = "airplay=/tmp/stereo.pipe", peer[40], extra[200], cfg[300], r[12];
  char *argv[14] = {exe, r, id}, *env[] = {cfg, NULL}, *save;
  int n = 3;
  strcpy(r, role == ROLE_LEADER ? "leader" : "follower");
  snprintf(cfg, sizeof cfg, "ALSA_CONFIG_PATH=%s/alsa.conf", dir_prog);
  if (role == ROLE_LEADER) argv[n++] = ap;
  else if (engine_peer[0]) { snprintf(peer, sizeof peer, "peer=%s", engine_peer); argv[n++] = peer; }
  snprintf(extra, sizeof extra, "%s", getenv("STEREOD_ARGS") ? getenv("STEREOD_ARGS") : "");
  for (char *a = strtok_r(extra, " ", &save); a && n < 13; a = strtok_r(NULL, " ", &save)) argv[n++] = a;
  ran(&engine, spawn(argv, env, NULL, "stereod.log", 0));
  tell_at = 0;
}
static void start_airplay(void) {
  char path[300], in[1024], out[2048], name[65], *o = name, exe[] = "./shairport-sync", c[] = "-c", lib[300], conf[300], frames[12], early[12];
  char *argv[] = {exe, c, conf, NULL}, *env[] = {lib, NULL};
  struct { const char *tag, *v; } put[] = {{"@NAME@", name}, {"@DIR@", dir_prog}, {"@NET@", airplay_net}, {"@FRAMES@", frames}, {"@EARLY@", early}};
  /* 0 = the delay the phone asks for, 2 s. Audio goes on to stereod "early" seconds before it is heard: enough
   * for the hop to the second speaker, and the rest of the delay is there to get lost packets from the phone again */
  int ms = S.airplay_ms * 2 / 5;
  snprintf(frames, sizeof frames, "%d", S.airplay_ms >= 2000 ? 0 : S.airplay_ms * 441 / 10);
  snprintf(early, sizeof early, "0.%03d", ms > 500 ? 500 : ms);
  snprintf(path, sizeof path, "%s/airplay.conf.in", dir_prog);
  if (read_file(path, in, sizeof in) < 0) return;
  for (const char *p = S.name; *p; p++) if (*p != '"' && *p != '\\' && (uint8_t)*p >= 0x20) *o++ = *p;
  *o = 0;
  size_t n = 0;
  for (const char *p = in; *p && n < sizeof out - 300;) {
    int i;
    for (i = 0; i < 5; i++) if (!strncmp(p, put[i].tag, strlen(put[i].tag))) break;
    if (i < 5) { n += sprintf(out + n, "%s", put[i].v); p += strlen(put[i].tag); }
    else out[n++] = *p++;
  }
  snprintf(conf, sizeof conf, "%s/airplay.conf", dir_run);
  write_file(conf, out, n);
  snprintf(lib, sizeof lib, "LD_LIBRARY_PATH=%s/lib", dir_prog);
  /* shairport-sync announces the machine's host name, which is the same on every speaker of this model. On a
   * home network with two pairs a phone could then connect to the wrong one. So give this pair its own, for
   * shairport-sync alone if the kernel can do that. An old pair without a tag keeps things as they were. */
  if (S.tag[0]) {
    char h[64];
    int old = open("/proc/self/ns/uts", O_RDONLY | O_CLOEXEC);
    host_name(h, ROLE_LEADER);
    strcat(h, "-airplay"); /* speakerd answers for the name without this */
    int own = old >= 0 && unshare(CLONE_NEWUTS) == 0;
    if (sethostname(h, strlen(h))) logmsg("cannot set the host name for AirPlay");
    ran(&airplay, spawn(argv, env, NULL, "airplay.log", 0));
    if (own && setns(old, CLONE_NEWUTS)) logmsg("cannot return to the host name of the speaker");
    if (old >= 0) close(old);
  } else ran(&airplay, spawn(argv, env, NULL, "airplay.log", 0));
}
void audio_network(void) {
  char want[40] = "", net[80] = "";
  if (role != ROLE_LEADER) {
    if (leader_reachable) snprintf(want, sizeof want, "%s", peer_ip);
    if (want[0] && strcmp(want, engine_peer)) { strcpy(engine_peer, want); stop(&engine); }
    return;
  }
  if (net_state >= NET_HOME) snprintf(net, sizeof net, "%s", net_interface());
  /* announcements are tied to the interface and its address, so start afresh when either changes */
  static char was[24];
  char now[24];
  snprintf(now, sizeof now, "%s%s", net, net_state >= NET_HOME ? net_ip : "");
  if (net[0] && strcmp(now, was)) { strcpy(was, now); strcpy(airplay_net, net); stop(&airplay); airplay.wait = 0; airplay.again = 0; }
}
void audio_name(void) { stop(&airplay); }
void audio_airplay_restart(void) { stop(&airplay); airplay.wait = 0; airplay.again = 0; } /* it reads its settings only when it starts */

static void prepare(void) {
  char *argv[] = {"sh", "./audio.sh", role == ROLE_LEADER ? "leader" : "follower", NULL}, run[280], conf[300];
  char *env[] = {run, conf, NULL};
  snprintf(run, sizeof run, "RUN=%s", dir_run);
  snprintf(conf, sizeof conf, "CONFIG_DIR=%s", dir_conf);
  prepare_pid = spawn(argv, env, NULL, "audio.log", 1);
  prepare_at = now_ms();
}
void audio_init(void) {
  s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (role != ROLE_AUTO) prepare();
}
static void gone(prog_t *p, int status) {
  int64_t t = now_ms();
  if (p->stopping) p->wait = 0;
  else {
    p->wait = t - p->started > 30000 || !p->wait ? 1000 : p->wait < 30000 ? p->wait * 2 : 30000;
    logmsg("%s stopped (%d), starting it again in %d s", p->name, status, p->wait / 1000);
  }
  p->pid = 0;
  p->again = t + (p->stopping ? 300 : p->wait);
}
void audio_reaped(pid_t pid, int status) {
  if (pid == prepare_pid) {
    prepare_pid = 0;
    prepare_ok = status == 0 || status == 3; /* 3: all but the Bluetooth input */
    audio_no_bt = status == 3;
    prepare_at = now_ms();
    if (status) logmsg("preparing the sound failed, see audio.log");
    if (prepare_ok) stage = A_RUN;
  }
  if (pid == engine.pid) gone(&engine, status);
  if (pid == airplay.pid) gone(&airplay, status);
}
static void trim_logs(void) { /* /tmp is memory */
  static const char *const logs[] = {"stereod.log", "airplay.log", "net.log", "audio.log", "speakerd.log"};
  for (int i = 0; i < 5; i++) {
    char p[300], b[32769];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir_run, logs[i]);
    if (stat(p, &st) || st.st_size < 131072) continue;
    FILE *f = fopen(p, "r+e");
    if (!f) continue;
    fseek(f, -32768, SEEK_END);
    size_t n = fread(b, 1, 32768, f);
    if (ftruncate(fileno(f), 0) == 0) { rewind(f); fwrite(b, 1, n, f); }
    fclose(f);
  }
}
void audio_poll(void) {
  int64_t t = now_ms();
  if (t > trim_at) { trim_at = t + 30000; trim_logs(); }
  if (role == ROLE_AUTO) return;
  if (prepare_pid && t - prepare_at > 90000) kill(-prepare_pid, SIGKILL);
  if (stage == A_PREPARE) {
    audio_error = prepare_ok == 0;
    if (!prepare_pid && t - prepare_at > 60000) prepare();
    return;
  }
  if (!engine.pid && t >= engine.again) start_engine();
  if (role == ROLE_LEADER && !airplay.pid && t >= airplay.again && airplay_net[0] && net_state >= NET_HOME && !env_int("NO_AIRPLAY", 0)) start_airplay();
  audio_error = engine.wait >= 8000;
  if (t >= tell_at) {
    hdr_t q = {.magic = MAGIC, .id = hash("stereo"), .type = 7};
    tell_at = t + 1000;
    if (engine.pid) { to_engine(&q, sizeof q); audio_settings(); } else playing = 0;
  }
}
void audio_stop(void) {
  if (prepare_pid) kill(-prepare_pid, SIGTERM);
  stop(&engine);
  stop(&airplay);
}
