/*
 * stereod - play one stereo stream on two speakers, left on one and right on the other.
 *
 * The leader collects audio (Bluetooth through an ALSA loopback card, AirPlay through
 * shairport-sync's "blockaudio" pipe), stamps every block with the time it must be heard,
 * plays its own channel and sends the other one to the follower as mono PCM over UDP.
 * Each speaker resamples very slightly so that its own sound chip follows the leader's clock.
 *
 * Times are CLOCK_MONOTONIC_RAW nanoseconds, the clock shairport-sync uses.
 *
 * usage: stereod leader|follower [key=value ...]
 *        stereod probe [out=hw:0,5]
 *        stereod volume <airplay volume> [port=N]
 *
 * The control program (speakerd) sends equalizer, balance and swap settings to the leader with
 * a P_DSP packet from this machine; the leader passes them on to the follower. Both filter their
 * own channel just before the output, so every source is covered and the amplifier's own tuning
 * and limiter still come after it.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef HAVE_ALSA
#include <alsa/asoundlib.h>
#endif

#define OUT_RATE 48000
#define PERIOD 480 /* 10 ms at the output */
#define MAXN 480   /* most frames in one block */
#define SLOTS 1024 /* blocks held; AirPlay is delivered about a second early */
#define MS 1000000LL
#define SEC 1000000000LL

enum { SRC_NONE, SRC_BT, SRC_AP };

/* ------------------------------------------------------------------ settings */
static struct {
  int leader, right, port, latency_ms, ap_offset_ms, amp, trim_us, ap_max, hold_ms, verbose;
  char out[128], bt[128], ap[128], mixer[64], card[32], id[32], peer[64];
  double sim_skew; /* test only: this machine's clock runs this many ppm fast ... */
  int64_t sim_off; /* ... and starts this far off */
} cfg = {.port = 47800, .latency_ms = 150, .amp = 1, .ap_max = 219, .hold_ms = 5000,
         .out = "hw:0,5", .bt = "hw:Loopback,1,0", .ap = "/tmp/shairport-sync-blockaudio",
         .mixer = "I2S0 Master Volume", .card = "hw:0", .id = "stereo"};

static volatile sig_atomic_t quit;
static void on_signal(int s) { (void)s; quit = 1; }

static int64_t raw_ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (int64_t)t.tv_sec * SEC + t.tv_nsec;
}
static int64_t sim_base;
static int64_t now_ns(void) {
  int64_t r = raw_ns();
  if (cfg.sim_skew == 0 && cfg.sim_off == 0) return r;
  return r + (int64_t)((r - sim_base) * cfg.sim_skew * 1e-6) + cfg.sim_off;
}
static void sleep_ms(int ms) { struct timespec t = {ms / 1000, (ms % 1000) * 1000000L}; nanosleep(&t, NULL); }

static void logmsg(const char *f, ...) {
  char b[400];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof b, f, a);
  va_end(a);
  fprintf(stderr, "[stereod %.1f] %s\n", raw_ns() / 1e9, b);
}
static void realtime(int prio) {
  struct sched_param p = {.sched_priority = prio};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &p); /* best effort */
}

/* --------------------------------------------------------------- block queue */
typedef struct {
  uint32_t seq, epoch, first; /* first = first seq of this epoch */
  int64_t t;                  /* when frame 0 must be heard, leader time */
  uint32_t rate;
  uint16_t n;
  uint8_t used;
  int16_t s[MAXN];
} block_t;

static block_t slots[SLOTS];
static pthread_mutex_t qlock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t q_epoch, q_first, q_high; /* q_high = highest seq seen + 1 */
static volatile uint32_t play_seq;        /* next block the renderer needs */

static int newer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static void q_new_epoch(uint32_t epoch, uint32_t first) { /* qlock held */
  q_epoch = epoch;
  q_first = first;
  q_high = first;
}
static void q_put(uint32_t epoch, uint32_t first, uint32_t seq, int64_t t, uint32_t rate, int n,
                  const int16_t *s) {
  pthread_mutex_lock(&qlock);
  if (q_epoch == 0 || newer(epoch, q_epoch)) q_new_epoch(epoch, first);
  if (epoch == q_epoch && n >= 0 && n <= MAXN && seq - first < 0x7fffffffu) {
    if (n > 0) {
      block_t *b = &slots[seq % SLOTS];
      b->seq = seq; b->epoch = epoch; b->first = first; b->t = t; b->rate = rate; b->n = n;
      memcpy(b->s, s, n * sizeof *s);
      b->used = 1;
      if (newer(seq + 1, q_high)) q_high = seq + 1;
    }
  }
  pthread_mutex_unlock(&qlock);
}
static void q_forget(void) { /* the leader restarted: accept whatever it numbers its audio with */
  pthread_mutex_lock(&qlock);
  q_epoch = 0;
  pthread_mutex_unlock(&qlock);
}
static int q_get(uint32_t seq, block_t *out) { /* 1 = found, 0 = missing, -1 = beyond the end */
  int r = 0;
  pthread_mutex_lock(&qlock);
  block_t *b = &slots[seq % SLOTS];
  if (!newer(q_high, seq)) r = -1;
  else if (b->used && b->seq == seq && b->epoch == q_epoch) { *out = *b; r = 1; }
  pthread_mutex_unlock(&qlock);
  return r;
}

/* ------------------------------------------------------------------- network */
#define MAGIC 0x53505231u /* "SPR1" */
enum { P_AUDIO = 1, P_PING, P_PONG, P_NACK, P_VOLUME, P_DSP, P_STATUS };
typedef struct __attribute__((packed)) {
  uint32_t magic, id;
  uint8_t type, flags;
  int16_t volume; /* raw mixer value to mirror, -1 = none */
  uint32_t seq, epoch, first, rate;
  int64_t t1, t2, t3; /* AUDIO: t1 = play time.  PING/PONG: clock exchange */
  uint16_t n;
} hdr_t;
typedef struct __attribute__((packed)) { hdr_t h; int16_t s[MAXN]; } pkt_t;

static int sock = -1;
static uint32_t pair_id;
static struct sockaddr_in peer;
static volatile int have_peer;
static volatile int64_t peer_seen; /* local time of the last packet from the other speaker */
static volatile int volume_now = -1;

static uint32_t hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }
static int peer_alive(void) { return have_peer && now_ns() - peer_seen < 3 * SEC; }

static int net_open(int port) {
  int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), one = 1, tos = 0xB8, buf = 262144;
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
  setsockopt(s, IPPROTO_IP, IP_TOS, &tos, sizeof tos); /* Wi-Fi voice queue */
  setsockopt(s, SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
  if (bind(s, (void *)&a, sizeof a) < 0) { logmsg("cannot bind port %d: %s", port, strerror(errno)); exit(1); }
  return s;
}
static void send_to(const struct sockaddr_in *a, const void *p, size_t n) {
  sendto(sock, p, n, MSG_DONTWAIT, (const void *)a, sizeof *a);
}

/* leader: sent blocks kept for retransmission */
static pkt_t history[SLOTS];
static pthread_mutex_t hlock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t stat_resent, stat_missing, stat_nacks, stat_resync, stat_xrun;

/* follower: clock offset, leader = local + offset(local) */
#define CS 160
static struct { int64_t local; double off, rtt; } cs[CS];
static int cs_n, cs_i;
static pthread_mutex_t clock_lock = PTHREAD_MUTEX_INITIALIZER;
static double clk_off, clk_skew; /* ns, ns per ns */
static int64_t clk_ref;
static volatile int clk_ok;

static int cmp_d(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }

static void clock_sample(int64_t t1, int64_t t2, int64_t t3, int64_t t4) {
  double rtt = (double)((t4 - t1) - (t3 - t2)), off = ((double)(t2 - t1) + (double)(t3 - t4)) / 2;
  if (rtt < 0 || rtt > 200 * MS) return;
  if (clk_ok) { /* the leader restarted or its clock jumped: start again */
    double e = off - (clk_off + clk_skew * (double)(t4 - clk_ref));
    if (fabs(e) > rtt / 2 + 20 * MS) { logmsg("leader clock changed, syncing again"); cs_n = cs_i = 0; clk_ok = 0; clk_skew = 0; q_forget(); }
  }
  cs[cs_i].local = (t1 + t4) / 2; cs[cs_i].off = off; cs[cs_i].rtt = rtt;
  cs_i = (cs_i + 1) % CS;
  if (cs_n < CS) cs_n++;
  if (cs_n < 8) return;
  /* fit a line through the exchanges with the shortest round trips: they queued least */
  double r[CS];
  for (int i = 0; i < cs_n; i++) r[i] = cs[i].rtt;
  qsort(r, cs_n, sizeof *r, cmp_d);
  double limit = r[cs_n / 4] + 1;
  int64_t ref = t4;
  double base = off, sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0, xmin = 0;
  for (int i = 0; i < cs_n; i++) {
    if (cs[i].rtt > limit) continue;
    double x = (double)(cs[i].local - ref), y = cs[i].off - base;
    n++; sx += x; sy += y; sxx += x * x; sxy += x * y;
    if (x < xmin) xmin = x;
  }
  double skew = 0, den = n * sxx - sx * sx;
  if (n >= 8 && xmin < -8e9 && den > 0) skew = (n * sxy - sx * sy) / den;
  else skew = clk_skew;
  if (skew > 3e-4) skew = 3e-4;
  if (skew < -3e-4) skew = -3e-4;
  pthread_mutex_lock(&clock_lock);
  clk_off = base + (sy - skew * sx) / n; /* the line at x = 0 */
  clk_skew = skew;
  clk_ref = ref;
  if (!clk_ok) logmsg("clock locked to the leader, round trip %.2f ms", r[0] / 1e6);
  clk_ok = 1;
  pthread_mutex_unlock(&clock_lock);
}
static double leader_time(double local) {
  if (cfg.leader) return local;
  pthread_mutex_lock(&clock_lock);
  double v = local + clk_off + clk_skew * (local - (double)clk_ref);
  pthread_mutex_unlock(&clock_lock);
  return v;
}

/* ------------------------------------------------ equalizer, balance and swap */
#define BANDS 9
static const double band_hz[BANDS] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
typedef struct __attribute__((packed)) { /* sent as the payload of P_DSP; gains in 0.1 dB */
  int16_t on, gain[BANDS], balance, swap, latency_ms;
} dsp_t;
static dsp_t dsp_want;
static volatile uint32_t dsp_version;
static pthread_mutex_t dsp_lock = PTHREAD_MUTEX_INITIALIZER;
static int base_right; /* the side this speaker plays when left and right are not swapped */
static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void dsp_set(const dsp_t *in, int leader_right) {
  dsp_t d = *in;
  d.on = !!d.on; d.swap = !!d.swap;
  for (int i = 0; i < BANDS; i++) d.gain[i] = clamp(d.gain[i], -100, 100);
  d.balance = clamp(d.balance, -100, 100);
  d.latency_ms = clamp(d.latency_ms, 60, 500);
  cfg.right = cfg.leader ? base_right ^ d.swap : !leader_right;
  if (cfg.leader) cfg.latency_ms = d.latency_ms;
  if (!memcmp(&d, &dsp_want, sizeof d)) return;
  pthread_mutex_lock(&dsp_lock);
  dsp_want = d;
  dsp_version++;
  pthread_mutex_unlock(&dsp_lock);
}

typedef struct { double b0, b1, b2, a1, a2; } biquad_t;
static void peaking(biquad_t *q, double hz, double db) {
  double A = pow(10, db / 40), w = 2 * M_PI * hz / OUT_RATE, al = sin(w) / (2 * 1.41), a0 = 1 + al / A;
  q->b0 = (1 + al * A) / a0; q->b1 = q->a1 = -2 * cos(w) / a0; q->b2 = (1 - al * A) / a0; q->a2 = (1 - al / A) / a0;
}
static double response_db(const biquad_t *q, double hz) { /* all bands together */
  double w = 2 * M_PI * hz / OUT_RATE, c = cos(w), c2 = cos(2 * w), s = sin(w), s2 = sin(2 * w), db = 0;
  for (int i = 0; i < BANDS; i++, q++) {
    double nr = q->b0 + q->b1 * c + q->b2 * c2, ni = q->b1 * s + q->b2 * s2;
    double dr = 1 + q->a1 * c + q->a2 * c2, di = q->a1 * s + q->a2 * s2;
    db += 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
  }
  return db;
}
/* The peak of the curve is taken off the level first, so the filters can never push the signal
 * above what the source sent: nothing clips and the amplifier's limiter sees no more than before. */
static double headroom_db(const double *gain) {
  biquad_t q[BANDS];
  double top = 0;
  for (int i = 0; i < BANDS; i++) peaking(&q[i], band_hz[i], gain[i]);
  for (double f = 20; f < 22000; f *= 1.06) { double v = response_db(q, f); if (v > top) top = v; }
  return top > 0 ? top + 0.05 : 0;
}
/* render thread only: filters n samples in place, moving gently to new settings */
static void dsp_run(float *x, int n) {
  static double gain[BANDS], goal[BANDS], level = 1, level_goal = 1, pre_goal = 1;
  static double x1[BANDS], x2[BANDS], y1[BANDS], y2[BANDS];
  static biquad_t q[BANDS];
  static uint32_t seen;
  static int flat = 1, moving, balance;
  if (seen != dsp_version) {
    pthread_mutex_lock(&dsp_lock);
    dsp_t d = dsp_want;
    seen = dsp_version;
    pthread_mutex_unlock(&dsp_lock);
    for (int i = 0; i < BANDS; i++) goal[i] = d.on ? d.gain[i] / 10.0 : 0;
    pre_goal = pow(10, -headroom_db(goal) / 20);
    balance = d.balance;
    moving = 1;
  }
  int alone = cfg.leader && !peer_alive(); /* then this speaker plays left and right mixed */
  double side = alone ? 1 : cfg.right ? (balance < 0 ? 1 + balance / 100.0 : 1) : (balance > 0 ? 1 - balance / 100.0 : 1);
  level_goal = pre_goal * side;
  if (moving) {
    moving = 0;
    flat = 1;
    for (int i = 0; i < BANDS; i++) {
      double d = goal[i] - gain[i];
      if (fabs(d) > 0.5) { d = d > 0 ? 0.5 : -0.5; moving = 1; }
      gain[i] += d;
      if (gain[i] != 0) flat = 0;
      peaking(&q[i], band_hz[i], gain[i]);
    }
  }
  double step = (level_goal - level) / n;
  if (fabs(level_goal - level) > 0.05) step = (level_goal > level ? 0.05 : -0.05) / n;
  /* turn down before the filters rise, and up only after they have fallen */
  if (step > 0 && moving) step = 0;
  for (int k = 0; k < n; k++) {
    double v = x[k] * (level += step);
    if (!flat)
      for (int i = 0; i < BANDS; i++) {
        double y = q[i].b0 * v + q[i].b1 * x1[i] + q[i].b2 * x2[i] - q[i].a1 * y1[i] - q[i].a2 * y2[i];
        x2[i] = x1[i]; x1[i] = v; y2[i] = y1[i]; y1[i] = v = fabs(y) < 1e-15 ? 0 : y;
      }
    x[k] = (float)v;
  }
  if (flat) for (int i = 0; i < BANDS; i++) x1[i] = x2[i] = y1[i] = y2[i] = 0;
}

static void set_airplay_volume(double v);
static void answer_status(const struct sockaddr_in *to);

static void *net_thread(void *arg) {
  (void)arg;
  realtime(40);
  static pkt_t p;
  while (!quit) {
    struct pollfd pf = {sock, POLLIN, 0};
    if (poll(&pf, 1, 200) <= 0) continue;
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    ssize_t got = recvfrom(sock, &p, sizeof p, 0, (void *)&from, &fl);
    int64_t t = now_ns();
    if (got < (ssize_t)sizeof(hdr_t) || p.h.magic != MAGIC || p.h.id != pair_id) continue;
    if (p.h.type == P_VOLUME) {
      if (from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) set_airplay_volume((double)p.h.t1 / 1000.0);
      continue;
    }
    int local = from.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
    if (p.h.type == P_STATUS) { if (local) answer_status(&from); continue; }
    if (p.h.type == P_DSP) {
      dsp_t d;
      if (got < (ssize_t)(sizeof(hdr_t) + sizeof d) || (cfg.leader ? !local : !have_peer || from.sin_addr.s_addr != peer.sin_addr.s_addr)) continue;
      memcpy(&d, p.s, sizeof d);
      dsp_set(&d, p.h.flags);
      continue;
    }
    if (cfg.leader && p.h.type == P_PING) {
      p.h.type = P_PONG;
      p.h.t2 = t;
      p.h.volume = volume_now;
      p.h.t3 = now_ns();
      send_to(&from, &p, sizeof(hdr_t));
      if (!peer_alive()) logmsg("other speaker connected from %s", inet_ntoa(from.sin_addr));
      peer = from; peer_seen = t; have_peer = 1;
      static int64_t told_at;
      static uint32_t told;
      if (t - told_at > SEC || told != dsp_version) { /* keep the other speaker's sound settings the same */
        told_at = t; told = dsp_version;
        p.h.type = P_DSP; p.h.flags = cfg.right;
        pthread_mutex_lock(&dsp_lock);
        memcpy(p.s, &dsp_want, sizeof dsp_want);
        pthread_mutex_unlock(&dsp_lock);
        send_to(&from, &p, sizeof(hdr_t) + sizeof dsp_want);
      }
    } else if (cfg.leader && p.h.type == P_NACK) {
      int n = p.h.n;
      if (n > 64 || got < (ssize_t)(sizeof(hdr_t) + n * 4)) continue;
      uint32_t want[64];
      memcpy(want, p.s, n * 4);
      for (int i = 0; i < n; i++) {
        static pkt_t copy;
        pthread_mutex_lock(&hlock);
        copy = history[want[i] % SLOTS];
        pthread_mutex_unlock(&hlock);
        if (copy.h.seq == want[i] && copy.h.magic == MAGIC) { stat_resent++; send_to(&from, &copy, sizeof(hdr_t) + copy.h.n * 2); }
      }
    } else if (!cfg.leader && p.h.type == P_PONG) {
      if (!peer_alive()) logmsg("found the leader at %s", inet_ntoa(from.sin_addr));
      peer = from; peer_seen = t; have_peer = 1;
      volume_now = p.h.volume;
      clock_sample(p.h.t1, p.h.t2, p.h.t3, t);
    } else if (!cfg.leader && p.h.type == P_AUDIO) {
      if (p.h.n > MAXN || got < (ssize_t)(sizeof(hdr_t) + p.h.n * 2) || p.h.rate < 8000 || p.h.rate > 192000) continue;
      peer_seen = t;
      volume_now = p.h.volume;
      static int16_t s[MAXN];
      memcpy(s, p.s, p.h.n * 2);
      q_put(p.h.epoch, p.h.first, p.h.seq, p.h.t1, p.h.rate, p.h.n, s);
    }
  }
  return NULL;
}

static void ask_for_missing(void) { /* follower, every 10 ms */
  static uint32_t asked_seq[SLOTS];
  static int64_t asked_at[SLOTS];
  pkt_t p = {.h = {.magic = MAGIC, .id = pair_id, .type = P_NACK}};
  uint32_t want[64];
  int n = 0;
  int64_t t = now_ns();
  pthread_mutex_lock(&qlock);
  uint32_t s = q_first;
  if (newer(play_seq, s)) s = play_seq;
  if (q_high - s > SLOTS) s = q_high - SLOTS;
  for (; newer(q_high, s) && n < 64; s++) {
    block_t *b = &slots[s % SLOTS];
    if (b->used && b->seq == s && b->epoch == q_epoch) continue;
    int i = s % SLOTS;
    if (asked_seq[i] == s && t - asked_at[i] < 25 * MS) continue;
    asked_seq[i] = s; asked_at[i] = t;
    want[n++] = s;
  }
  pthread_mutex_unlock(&qlock);
  if (n && have_peer) {
    p.h.n = n;
    memcpy(p.s, want, n * 4);
    send_to(&peer, &p, sizeof(hdr_t) + n * 4);
    stat_nacks += n;
  }
}

/* ------------------------------------------------------- mixer and amplifier */
static int mixer_get(void) {
#ifdef HAVE_ALSA
  if (!cfg.mixer[0]) return -1;
  snd_ctl_t *c;
  int v = -1;
  if (snd_ctl_open(&c, cfg.card, 0) < 0) return -1;
  snd_ctl_elem_value_t *e;
  snd_ctl_elem_value_alloca(&e);
  snd_ctl_elem_value_set_interface(e, SND_CTL_ELEM_IFACE_MIXER);
  snd_ctl_elem_value_set_name(e, cfg.mixer);
  if (snd_ctl_elem_read(c, e) >= 0) v = snd_ctl_elem_value_get_integer(e, 0);
  snd_ctl_close(c);
  return v;
#else
  return -1;
#endif
}
static void mixer_set(int v) {
  if (v < 0 || v > 255 || !cfg.mixer[0]) return;
#ifdef HAVE_ALSA
  snd_ctl_t *c;
  if (snd_ctl_open(&c, cfg.card, 0) < 0) return;
  snd_ctl_elem_value_t *e;
  snd_ctl_elem_value_alloca(&e);
  snd_ctl_elem_value_set_interface(e, SND_CTL_ELEM_IFACE_MIXER);
  snd_ctl_elem_value_set_name(e, cfg.mixer);
  snd_ctl_elem_value_set_integer(e, 0, v);
  if (snd_ctl_elem_write(c, e) < 0) logmsg("cannot set the volume");
  snd_ctl_close(c);
#endif
}

/* AD82584F register 0x02: 0x7f = muted, 0x00 = playing (measured in putty9/putty10) */
static int amp_reg(int write, uint8_t val) {
  if (!cfg.amp) return -1;
  int fd = open("/dev/i2c-2", O_RDWR | O_CLOEXEC), r = -1;
  if (fd < 0) return -1;
  if (ioctl(fd, I2C_SLAVE_FORCE, 0x30) >= 0) {
    union i2c_smbus_data d = {.byte = val};
    struct i2c_smbus_ioctl_data a = {write ? I2C_SMBUS_WRITE : I2C_SMBUS_READ, 0x02, I2C_SMBUS_BYTE_DATA, &d};
    if (ioctl(fd, I2C_SMBUS, &a) >= 0) r = d.byte;
  }
  close(fd);
  return r;
}
static volatile int amp_wanted;
static int amp_ours;
static void amp_poll(void) { /* the stock ui_manager may mute it behind our back, so keep checking */
  if (amp_wanted) {
    if (amp_reg(0, 0) == 0x7f) { amp_reg(1, 0x00); amp_ours = 1; }
  } else if (amp_ours) {
    amp_reg(1, 0x7f);
    amp_ours = 0;
  }
}

/* ------------------------------------------------------------- leader: sources */
static pthread_mutex_t src_lock = PTHREAD_MUTEX_INITIALIZER;
static int src_now, src_active[3], src_vol[3] = {-1, -1, -1};
static uint32_t tx_seq = 1, tx_epoch, tx_first;

static void flush_stream(void) { /* src_lock held */
  tx_epoch++;
  tx_first = tx_seq;
  q_put(tx_epoch, tx_first, tx_seq, 0, 48000, 0, NULL);
  if (peer_alive()) {
    hdr_t h = {.magic = MAGIC, .id = pair_id, .type = P_AUDIO, .volume = volume_now, .seq = tx_seq,
               .epoch = tx_epoch, .first = tx_first, .rate = 48000};
    for (int i = 0; i < 3; i++) send_to(&peer, &h, sizeof h);
  }
}
static void switch_to(int s) { /* src_lock held */
  static const char *name[] = {"nothing", "Bluetooth", "AirPlay"};
  if (s == src_now) return;
  int v = mixer_get();
  if (src_now) src_vol[src_now] = v;
  if (s && src_vol[s] >= 0 && src_now) mixer_set(src_vol[s]); /* each source keeps its own volume */
  src_now = s;
  flush_stream();
  logmsg("now playing: %s", name[s]);
}
static void source_state(int s, int active) {
  pthread_mutex_lock(&src_lock);
  if (active && !src_active[s]) { src_active[s] = 1; switch_to(s); } /* whoever starts last wins */
  if (!active && src_active[s]) {
    src_active[s] = 0;
    if (src_now == s) switch_to(src_active[SRC_AP] ? SRC_AP : src_active[SRC_BT] ? SRC_BT : SRC_NONE);
  }
  pthread_mutex_unlock(&src_lock);
}
static void emit(int s, int64_t t, uint32_t rate, const int16_t *st, int n) {
  pthread_mutex_lock(&src_lock);
  if (src_now == s) {
    while (n > 0) {
      int k = n > MAXN ? MAXN : n, other = peer_alive();
      int16_t mine[MAXN];
      pkt_t p;
      p.h = (hdr_t){.magic = MAGIC, .id = pair_id, .type = P_AUDIO, .volume = volume_now, .seq = tx_seq,
                    .epoch = tx_epoch, .first = tx_first, .rate = rate, .t1 = t, .n = k};
      for (int i = 0; i < k; i++) {
        int l = st[2 * i], r = st[2 * i + 1];
        /* alone, this speaker plays both channels mixed */
        mine[i] = !other ? (l + r) / 2 : cfg.right ? r : l;
        p.s[i] = cfg.right ? l : r;
      }
      q_put(tx_epoch, tx_first, tx_seq, t, rate, k, mine);
      pthread_mutex_lock(&hlock);
      memcpy(&history[tx_seq % SLOTS], &p, sizeof(hdr_t) + k * 2);
      pthread_mutex_unlock(&hlock);
      if (other) send_to(&peer, &p, sizeof(hdr_t) + k * 2);
      tx_seq++;
      st += 2 * k; n -= k; t += (int64_t)k * SEC / rate;
    }
  }
  pthread_mutex_unlock(&src_lock);
}

/* for speakerd: flags = source (0 none, 1 Bluetooth, 2 AirPlay), n = other speaker connected */
static void answer_status(const struct sockaddr_in *to) {
  hdr_t h = {.magic = MAGIC, .id = pair_id, .type = P_STATUS, .volume = volume_now,
             .flags = src_now, .n = peer_alive(), .seq = cfg.right, .epoch = dsp_version, .first = stat_missing};
  send_to(to, &h, sizeof h);
}

/* AirPlay volume is -30..0 dB, or -144 for mute.  The stock player sets phone volume 0..127 plus 119. */
static void set_airplay_volume(double v) {
  int raw = v <= -100 ? 0 : (int)lround(119 + (v + 30) / 30 * (cfg.ap_max - 119));
  if (raw > cfg.ap_max) raw = cfg.ap_max;
  if (raw < 0) raw = 0;
  pthread_mutex_lock(&src_lock);
  src_vol[SRC_AP] = raw;
  if (src_now == SRC_AP || src_now == SRC_NONE) mixer_set(raw);
  pthread_mutex_unlock(&src_lock);
}

/* Bluetooth: the loopback card moves in 10 ms steps, so fit a smooth timeline to the capture count */
static struct { int on; double t0, per; int64_t count; } tl;
static int64_t timeline(int64_t measured, int n, uint32_t rate) { /* time of the block's first frame */
  double nominal = 1e9 / rate;
  if (tl.on) {
    double pred = tl.t0 + tl.per * (double)tl.count, e = (double)measured - pred;
    if (fabs(e) > 40 * MS) tl.on = 0; /* overrun or a long stall */
    else {
      tl.t0 += 0.004 * e;
      tl.per += 4e-6 * e / n;
      if (tl.per > nominal * 1.0005) tl.per = nominal * 1.0005;
      if (tl.per < nominal * 0.9995) tl.per = nominal * 0.9995;
      if (tl.count > (int64_t)rate * 60) { tl.t0 += tl.per * (double)tl.count; tl.count = 0; }
    }
  }
  if (!tl.on) { tl.on = 1; tl.t0 = (double)measured; tl.per = nominal; tl.count = 0; }
  int64_t t = (int64_t)(tl.t0 + tl.per * (double)tl.count);
  tl.count += n;
  return t;
}
static void bt_block(const int16_t *s, int n, int64_t first_frame_captured) {
  static int64_t loud_at;
  static int heard;
  int64_t t = timeline(first_frame_captured, n, 48000), now = now_ns();
  int loud = 0;
  for (int i = 0; i < 2 * n && !loud; i++) loud = s[i] != 0;
  if (loud) { loud_at = now; heard = 1; }
  int active = heard && now - loud_at < cfg.hold_ms * MS;
  source_state(SRC_BT, active);
  if (active) emit(SRC_BT, t + cfg.latency_ms * MS, 48000, s, n);
}

static void sim_source(void) { /* test signal: identical noise bursts on both channels, 10 ms clock ticks */
  int64_t start = now_ns(), done = 0;
  uint32_t r = 1;
  double lp = 0;
  while (!quit) {
    sleep_ms(3);
    int64_t tick = (now_ns() - start) / (10 * MS);
    while (done < tick) {
      int16_t s[2 * PERIOD];
      for (int i = 0; i < PERIOD; i++) {
        r = r * 1664525u + 1013904223u;
        lp += 0.35 * ((int16_t)(r >> 16) / 3.0 - lp);
        s[2 * i] = s[2 * i + 1] = (int16_t)lp;
      }
      done++;
      bt_block(s, PERIOD, now_ns() - (tick - done + 1) * 10 * MS);
    }
  }
}

static void *bt_thread(void *arg) {
  (void)arg;
  realtime(45);
  if (!strncmp(cfg.bt, "sim", 3)) { sim_source(); return NULL; }
#ifdef HAVE_ALSA
  int told = 0;
  while (!quit) {
    snd_pcm_t *c;
    int e = snd_pcm_open(&c, cfg.bt, SND_PCM_STREAM_CAPTURE, 0);
    if (e >= 0 && (e = snd_pcm_set_params(c, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 0, 200000)) < 0) snd_pcm_close(c);
    if (e < 0) {
      if (!told++) logmsg("Bluetooth input %s: %s", cfg.bt, snd_strerror(e));
      sleep_ms(1000);
      continue;
    }
    logmsg("Bluetooth input %s is open", cfg.bt);
    told = 0;
    tl.on = 0;
    snd_pcm_start(c);
    while (!quit) {
      int16_t s[2 * PERIOD];
      snd_pcm_sframes_t n = snd_pcm_readi(c, s, PERIOD), more;
      if (n < 0) {
        if ((n = snd_pcm_recover(c, n, 1)) < 0) { logmsg("Bluetooth input lost: %s", snd_strerror(n)); break; }
        snd_pcm_start(c);
        tl.on = 0;
        continue;
      }
      if (n == 0) continue;
      if (snd_pcm_delay(c, &more) < 0) more = 0;
      bt_block(s, n, now_ns() - (int64_t)(n + more) * SEC / 48000);
    }
    snd_pcm_close(c);
  }
#endif
  return NULL;
}

/* AirPlay: records from shairport-sync's blockaudio pipe (ADVANCED TOPICS/BlockAudio.md, version 1) */
static uint32_t crc32_of(const uint8_t *p, size_t n) {
  uint32_t c = ~0u;
  while (n--) { c ^= *p++; for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & (0 - (c & 1))); }
  return ~c;
}
static int ap_header_ok(const uint8_t *h) {
  uint8_t c[40];
  uint32_t crc;
  if (memcmp(h, "SSBA", 4)) return 0;
  memcpy(c, h, 40);
  memcpy(&crc, c + 16, 4);
  memset(c + 16, 0, 4);
  return crc == crc32_of(c, 40);
}
static void *ap_thread(void *arg) {
  (void)arg;
  realtime(44);
  static uint8_t buf[262144];
  size_t have = 0;
  int64_t last = 0;
  if (!strcmp(cfg.ap, "none")) return NULL;
  mkfifo(cfg.ap, 0600);
  int fd = open(cfg.ap, O_RDWR | O_NONBLOCK | O_CLOEXEC); /* RDWR: never see end of file */
  if (fd < 0) { logmsg("AirPlay pipe %s: %s", cfg.ap, strerror(errno)); return NULL; }
  while (!quit) {
    struct pollfd pf = {fd, POLLIN, 0};
    if (poll(&pf, 1, 200) > 0) {
      ssize_t n = read(fd, buf + have, sizeof buf - have);
      if (n > 0) have += n;
    }
    size_t at = 0;
    while (have - at >= 40) {
      uint8_t *h = buf + at;
      if (!ap_header_ok(h)) { at++; continue; } /* cut-off record: find the next one */
      uint16_t hl, flags;
      uint32_t pl, fmt;
      int64_t t;
      memcpy(&hl, h + 6, 2); memcpy(&pl, h + 8, 4); memcpy(&flags, h + 20, 2);
      memcpy(&fmt, h + 24, 4); memcpy(&t, h + 32, 8);
      if (hl < 40 || pl > sizeof buf / 2) { at++; continue; }
      if (have - at < hl + pl) break;
      uint32_t rate = ((fmt >> 6) & 0x7ffff) * 2;
      if (flags & 2) { pthread_mutex_lock(&src_lock); if (src_now == SRC_AP) flush_stream(); pthread_mutex_unlock(&src_lock); }
      if (flags & 4) source_state(SRC_AP, 0);
      if ((flags & 1) && pl && (fmt & 63) == 3 && (fmt >> 25) == 2 && rate >= 8000 && rate <= 192000) {
        static int16_t s[131072 / 2];
        int n = pl / 4;
        memcpy(s, h + hl, pl);
        last = now_ns();
        source_state(SRC_AP, 1);
        emit(SRC_AP, t + cfg.ap_offset_ms * MS, rate, s, n);
      }
      at += hl + pl;
    }
    memmove(buf, buf + at, have - at);
    have -= at;
    if (have == sizeof buf) have = 0;
    if (src_active[SRC_AP] && now_ns() - last > 3 * SEC) source_state(SRC_AP, 0);
  }
  close(fd);
  return NULL;
}

/* -------------------------------------------------------------------- output */
typedef struct {
  int sim, fmt32, gran;
  int64_t written, t0; /* sim */
  double ppm;
  FILE *f;
#ifdef HAVE_ALSA
  snd_pcm_t *pcm;
#endif
} dac_t;

static int dac_open(dac_t *d) {
  static int told;
  d->written = 0;
  if (!strncmp(cfg.out, "sim:", 4)) { /* sim:file:ppm:granularity */
    char file[100] = "";
    d->sim = 1; d->gran = 1; d->ppm = 0;
    sscanf(cfg.out + 4, "%99[^:]:%lf:%d", file, &d->ppm, &d->gran);
    if (!d->f) d->f = fopen(file, "wb");
    d->t0 = raw_ns();
    int64_t mark[4] = {0x4b52414d4b52414dLL, d->t0, (int64_t)(d->ppm * 1000), 0};
    fwrite(mark, 1, sizeof mark, d->f);
    return 0;
  }
#ifdef HAVE_ALSA
  int e = snd_pcm_open(&d->pcm, cfg.out, SND_PCM_STREAM_PLAYBACK, 0);
  if (e < 0) {
    if (!told++) logmsg("output %s: %s", cfg.out, snd_strerror(e));
    return -1;
  }
  snd_pcm_hw_params_t *h;
  snd_pcm_sw_params_t *w;
  snd_pcm_hw_params_alloca(&h);
  snd_pcm_sw_params_alloca(&w);
  snd_pcm_uframes_t per = PERIOD, size = PERIOD * 8;
  unsigned rate = OUT_RATE;
  snd_pcm_hw_params_any(d->pcm, h);
  snd_pcm_hw_params_set_access(d->pcm, h, SND_PCM_ACCESS_RW_INTERLEAVED);
  d->fmt32 = snd_pcm_hw_params_set_format(d->pcm, h, SND_PCM_FORMAT_S32_LE) >= 0;
  if (!d->fmt32) snd_pcm_hw_params_set_format(d->pcm, h, SND_PCM_FORMAT_S16_LE);
  if ((e = snd_pcm_hw_params_set_channels(d->pcm, h, 2)) < 0 || (e = snd_pcm_hw_params_set_rate_near(d->pcm, h, &rate, 0)) < 0 ||
      rate != OUT_RATE || (e = snd_pcm_hw_params_set_period_size_near(d->pcm, h, &per, 0)) < 0 ||
      (e = snd_pcm_hw_params_set_buffer_size_near(d->pcm, h, &size)) < 0 || (e = snd_pcm_hw_params(d->pcm, h)) < 0) {
    logmsg("output %s refused 48 kHz stereo: %s", cfg.out, snd_strerror(e));
    snd_pcm_close(d->pcm);
    return -1;
  }
  snd_pcm_sw_params_current(d->pcm, w);
  snd_pcm_sw_params_set_start_threshold(d->pcm, w, PERIOD * 2);
  snd_pcm_sw_params(d->pcm, w);
  logmsg("output %s open: %s, period %lu, buffer %lu", cfg.out, d->fmt32 ? "S32" : "S16", per, size);
  told = 0;
  return 0;
#else
  (void)told;
  return -1;
#endif
}
static void dac_close(dac_t *d) {
  if (d->sim) { fflush(d->f); return; }
#ifdef HAVE_ALSA
  snd_pcm_drop(d->pcm);
  snd_pcm_close(d->pcm);
#endif
}
/* frames queued ahead of the next one we write, and when that was true (local clock); <0 = broken */
static long dac_delay(dac_t *d, int64_t *when) {
  if (d->sim) {
    int64_t r = raw_ns(), played = (int64_t)((double)(r - d->t0) * 1e-9 * OUT_RATE * (1 + d->ppm * 1e-6));
    *when = now_ns();
    played -= played % d->gran;
    return d->written - played;
  }
#ifdef HAVE_ALSA
  for (int i = 0; i < 4; i++) {
    snd_pcm_sframes_t n;
    int64_t a = now_ns();
    if (snd_pcm_state(d->pcm) == SND_PCM_STATE_XRUN || snd_pcm_delay(d->pcm, &n) < 0) return -1;
    int64_t b = now_ns();
    *when = a + (b - a) / 2;
    if (b - a < 200000 || i == 3) return n;
  }
#endif
  return -1;
}
static int dac_write(dac_t *d, const float *x) {
  if (d->sim) {
    int16_t s[PERIOD];
    for (int i = 0; i < PERIOD; i++) s[i] = (int16_t)lrintf(x[i]);
    fwrite(s, 2, PERIOD, d->f);
    d->written += PERIOD;
    return 0;
  }
#ifdef HAVE_ALSA
  int32_t b32[2 * PERIOD];
  int16_t b16[2 * PERIOD];
  for (int i = 0; i < PERIOD; i++) { /* both slots get the same channel, whichever one feeds the driver */
    float v = x[i] > 32767 ? 32767 : x[i] < -32768 ? -32768 : x[i];
    if (d->fmt32) b32[2 * i] = b32[2 * i + 1] = (int32_t)(v * 65536.0f);
    else b16[2 * i] = b16[2 * i + 1] = (int16_t)lrintf(v);
  }
  snd_pcm_sframes_t n = snd_pcm_writei(d->pcm, d->fmt32 ? (void *)b32 : (void *)b16, PERIOD);
  if (n < 0) return snd_pcm_recover(d->pcm, n, 1) < 0 ? -2 : -1;
  d->written += n;
  return 0;
#else
  return -2;
#endif
}

/* ------------------------------------------------------------------ renderer */
#define TAPS 32
#define PHASES 256
static float sinc[PHASES + 1][TAPS];
static void make_filter(void) {
  for (int p = 0; p <= PHASES; p++) {
    double sum = 0;
    for (int k = 0; k < TAPS; k++) {
      double x = k - (TAPS / 2 - 1) - (double)p / PHASES, w = 0.5 + 0.5 * cos(M_PI * x / (TAPS / 2));
      double a = 0.94, v = fabs(x) < 1e-9 ? a : sin(M_PI * a * x) / (M_PI * x);
      sinc[p][k] = fabs(x) > TAPS / 2 ? 0 : v * w;
      sum += sinc[p][k];
    }
    for (int k = 0; k < TAPS; k++) sinc[p][k] /= sum;
  }
}

#define FIFO 8192
static float fifo[FIFO + MAXN];
static int fifo_n;
static double pos;               /* read position in fifo, in frames */
static double tag_t;             /* leader time of fifo frame tag_i */
static int tag_i;
static uint32_t cur_rate;
static double integ;             /* learned difference between this sound chip and the leader, ratio */
static volatile double show_err, show_ppm;

static float sample_at(double p) {
  int i = (int)p;
  double f = (p - i) * PHASES;
  int ph = (int)f;
  float a = (float)(f - ph), v = 0;
  const float *x = fifo + i - (TAPS / 2 - 1), *c0 = sinc[ph], *c1 = sinc[ph + 1];
  for (int k = 0; k < TAPS; k++) v += x[k] * (c0[k] + a * (c1[k] - c0[k]));
  return v;
}
static void append(const int16_t *s, int n, double t, int fade_in) {
  if (fifo_n > FIFO / 2) { /* discard what has been played */
    int drop = (int)pos - TAPS;
    if (drop > 0) { memmove(fifo, fifo + drop, (fifo_n - drop) * sizeof *fifo); fifo_n -= drop; pos -= drop; tag_i -= drop; }
  }
  if (fifo_n + n > FIFO + MAXN) return;
  tag_i = fifo_n; tag_t = t;
  for (int i = 0; i < n; i++) fifo[fifo_n + i] = s ? s[i] * (fade_in && i < 64 ? i / 64.0f : 1.0f) : 0;
  if (!s) for (int i = 0; i < 64 && fifo_n - 1 - i > pos + 1; i++) fifo[fifo_n - 1 - i] *= i / 64.0f; /* fade out before the gap */
  fifo_n += n;
}

static void *render_thread(void *arg) {
  (void)arg;
  realtime(50);
  make_filter();
  dac_t d = {0};
  int open = 0, running = 0, gap = 0, bad = 0, meas = 0, target = PERIOD * 3;
  int64_t idle_since = 0, written = 0;
  double D = 0, Dr = 0;  /* local time at which output frame 0 was heard, and its drift per period */
  uint32_t epoch = 0;
  static float out[PERIOD];
  static block_t b;
  while (!quit) {
    pthread_mutex_lock(&qlock);
    uint32_t qe = q_epoch, qf = q_first, qh = q_high;
    pthread_mutex_unlock(&qlock);
    int fade = 0;
    if (qe != epoch) { epoch = qe; play_seq = qf; fade = running; running = 0; }
    int pending = qe && newer(qh, play_seq) && (cfg.leader || clk_ok);
    if (!open) {
      if (!pending) { sleep_ms(5); continue; }
      if (dac_open(&d) < 0) { pthread_mutex_lock(&qlock); play_seq = q_high; pthread_mutex_unlock(&qlock); sleep_ms(500); continue; }
      open = 1; meas = 0; written = 0; idle_since = 0; amp_wanted = 1; amp_poll();
      memset(out, 0, sizeof out);
      for (int i = 0; i < 3; i++) { dac_write(&d, out); written += PERIOD; }
    }
    /* when will the next frame we write be heard? */
    int64_t when;
    long q = dac_delay(&d, &when);
    if (q < 0) { /* underrun: start the output again */
      stat_xrun++;
      if (d.sim) { dac_close(&d); open = 0; running = 0; continue; }
      if (dac_write(&d, memset(out, 0, sizeof out)) == -2) { dac_close(&d); open = 0; }
      meas = 0; written = 0; running = 0; d.written = 0;
      continue;
    }
    if (q > target) { sleep_ms(1); continue; }
    double m = (double)when + (double)(q - written) * 1e9 / OUT_RATE; /* smooth this: it carries the hardware's step size */
    if (meas == 0) { D = m; Dr = 0; }
    else {
      double g = meas < 100 ? 1.0 / (meas + 1) : 0.01, e = m - (D + Dr);
      D += Dr + g * e;
      if (meas > 50) Dr += 2.5e-5 * e;
    }
    meas++;
    double T = leader_time(D + (double)written * 1e9 / OUT_RATE) - cfg.trim_us * 1000.0, frame = 1e9 / OUT_RATE;
    memset(out, 0, sizeof out);
    int from = 0;
    if (fade && fifo_n - pos > PERIOD + TAPS) /* the stream was cut: fade instead of clicking */
      for (int i = 0; i < PERIOD; i++, pos += cur_rate / (double)OUT_RATE)
        if ((int)pos + TAPS / 2 + 1 < fifo_n) out[i] = sample_at(pos) * (1.0f - i / (float)PERIOD);
    if (!running && !fade && pending && meas >= 3) {
      int r;
      while ((r = q_get(play_seq, &b)) >= 0) { /* skip what is already too late */
        if (r == 1 && (double)b.t + b.n * 1e9 / b.rate > T) break;
        play_seq++;
      }
      if (r == 1 && (double)b.t < T + PERIOD * frame) {
        cur_rate = b.rate;
        memset(fifo, 0, sizeof fifo);
        fifo_n = TAPS;
        append(b.s, b.n, (double)b.t, 1);
        play_seq++;
        double late = T - (double)b.t; /* >0: join in the middle of the block */
        if (late < 0) from = (int)ceil(-late / frame);
        pos = tag_i + (from * frame + late) * cur_rate / 1e9;
        running = 1; gap = 0; bad = 0;
      }
    }
    if (running) {
      double at = tag_t + (pos - tag_i) * 1e9 / cur_rate, err = at - (T + from * frame); /* >0: we are early */
      show_err = err;
      if (fabs(err) > 8 * MS) { if (++bad > 5) { stat_resync++; running = 0; memset(out, 0, sizeof out); goto write; } }
      else {
        bad = 0;
        if (meas > 100) integ += 0.04 * (err * 1e-9) * 0.01;
        if (integ > 5e-4) integ = 5e-4;
        if (integ < -5e-4) integ = -5e-4;
      }
      double trim = 0.4 * err * 1e-9 + integ;
      if (trim > 1e-3) trim = 1e-3;
      if (trim < -1e-3) trim = -1e-3;
      show_ppm = integ * 1e6;
      double step = (double)cur_rate / OUT_RATE * (1 - trim);
      while (fifo_n < pos + PERIOD * step + TAPS) {
        int r = q_get(play_seq, &b);
        double expect = tag_t + (fifo_n - tag_i) * 1e9 / cur_rate;
        if (r == 1 && b.rate != cur_rate) { running = 0; break; }
        if (r == 1) {
          double jump = (double)b.t - expect;
          if (jump > 5 * MS) { /* a hole in the source: silence up to the next block */
            int n = (int)(jump * cur_rate / 1e9);
            append(NULL, n > MAXN ? MAXN : n, expect, 0);
            gap = 1;
            continue;
          }
          if (jump < -5 * MS) { play_seq++; continue; }
          append(b.s, b.n, (double)b.t, gap > 0);
          gap = 0;
        } else { /* lost, or the end of the stream */
          if (r == 0) stat_missing++;
          if (r == -1 && ++gap > 15) { running = 0; break; }
          append(NULL, cur_rate / 100, expect, 0);
          if (r == 0 && !gap) gap = 1;
          if (r == -1) continue; /* it may still arrive; its time will tell where it belongs */
        }
        play_seq++;
      }
      if (running)
        for (int i = from; i < PERIOD; i++, pos += step) out[i] = sample_at(pos);
    }
  write:
    dsp_run(out, PERIOD);
    if (running || pending) idle_since = 0;
    else if (!idle_since) idle_since = now_ns();
    else if (now_ns() - idle_since > 2 * SEC) {
      amp_wanted = 0; amp_poll();
      dac_close(&d);
      open = 0;
      continue;
    }
    int w = dac_write(&d, out);
    if (w == 0) written += PERIOD;
    else { stat_xrun++; meas = 0; written = 0; running = 0; if (w == -2) { dac_close(&d); open = 0; } }
  }
  if (open) dac_close(&d);
  return NULL;
}

/* --------------------------------------------------------------------- probe */
static int probe(void) {
  dac_t d = {0};
  cfg.amp = 0;
  if (dac_open(&d) < 0) return 1;
  float z[PERIOD] = {0};
  long last = -1, steps[8] = {0}, nsteps = 0, minstep = 1 << 30, maxstep = 0;
  int64_t w = 0, t, t_first = 0, w_first = 0, t_end = 0;
  double p_first = 0, p_end = 0;
  (void)steps;
  for (int i = 0; i < 3; i++) { dac_write(&d, z); w += PERIOD; }
  int64_t start = now_ns();
  while (now_ns() - start < 20 * SEC && !quit) {
    long q = dac_delay(&d, &t);
    if (q < 0) { printf("underrun\n"); break; }
    long played = w - q;
    if (last >= 0 && played != last) {
      long s = played - last;
      if (s < minstep) minstep = s;
      if (s > maxstep) maxstep = s;
      nsteps++;
      if (now_ns() - start > 2 * SEC) {
        if (!t_first) { t_first = t; p_first = played; w_first = w; }
        t_end = t; p_end = played;
      }
    }
    last = played;
    if (q < PERIOD * 3) { if (dac_write(&d, z) < 0) break; w += PERIOD; }
    else { struct timespec ts = {0, 200000}; nanosleep(&ts, NULL); }
  }
  (void)w_first;
  printf("position moves in steps of %ld to %ld frames (%ld steps)\n", minstep, maxstep, nsteps);
  if (t_end > t_first) printf("sound chip runs %.1f ppm against the CPU clock\n", ((p_end - p_first) / ((double)(t_end - t_first) * 1e-9) / OUT_RATE - 1) * 1e6);
  dac_close(&d);
  return 0;
}

/* ---------------------------------------------------------------------- main */
static void setting(const char *a) {
  const char *v = strchr(a, '=');
  if (!v) { fprintf(stderr, "expected key=value, got %s\n", a); exit(2); }
  size_t k = v - a;
  v++;
#define STR(name, dst) if (k == strlen(name) && !strncmp(a, name, k)) { snprintf(dst, sizeof dst, "%s", v); return; }
#define NUM(name, dst) if (k == strlen(name) && !strncmp(a, name, k)) { dst = atoi(v); return; }
  STR("out", cfg.out) STR("bt", cfg.bt) STR("airplay", cfg.ap) STR("mixer", cfg.mixer) STR("card", cfg.card)
  STR("id", cfg.id) STR("peer", cfg.peer)
  NUM("port", cfg.port) NUM("latency", cfg.latency_ms) NUM("airplay_offset", cfg.ap_offset_ms) NUM("amp", cfg.amp)
  NUM("trim_us", cfg.trim_us) NUM("airplay_max", cfg.ap_max) NUM("hold", cfg.hold_ms) NUM("verbose", cfg.verbose)
  if (!strncmp(a, "side=", 5)) { cfg.right = (*v == 'r' || *v == 'R'); return; }
  if (!strncmp(a, "sim_skew=", 9)) { cfg.sim_skew = atof(v); return; }
  if (!strncmp(a, "sim_offset_ms=", 14)) { cfg.sim_off = atoll(v) * MS; return; }
  fprintf(stderr, "unknown setting %s\n", a);
  exit(2);
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: stereod leader|follower|probe|volume [key=value ...]\n"); return 2; }
  signal(SIGPIPE, SIG_IGN);
  struct sigaction sa = {.sa_handler = on_signal};
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGINT, &sa, NULL);
  sim_base = raw_ns();
  int first = 2;
  if (!strcmp(argv[1], "volume")) first = 3;
  cfg.leader = !strcmp(argv[1], "leader");
  cfg.right = !strcmp(argv[1], "follower");
  for (int i = first; i < argc; i++) setting(argv[i]);
  pair_id = hash(cfg.id);
  if (!strcmp(argv[1], "probe")) return probe();
  if (!strcmp(argv[1], "volume")) { /* called by shairport-sync */
    if (argc < 3) return 2;
    hdr_t h = {.magic = MAGIC, .id = pair_id, .type = P_VOLUME, .t1 = (int64_t)(atof(argv[2]) * 1000)};
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(cfg.port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    return sendto(s, &h, sizeof h, 0, (void *)&a, sizeof a) < 0;
  }
  if (!cfg.leader && strcmp(argv[1], "follower")) { fprintf(stderr, "first argument must be leader or follower\n"); return 2; }
  mlockall(MCL_CURRENT | MCL_FUTURE);
  tx_epoch = (uint32_t)(raw_ns() / MS) | 1; /* a restarted leader must look newer than before */
  sock = net_open(cfg.leader ? cfg.port : cfg.port + 1);
  struct sockaddr_in target = {.sin_family = AF_INET, .sin_port = htons(cfg.port), .sin_addr.s_addr = htonl(INADDR_BROADCAST)};
  if (cfg.peer[0]) {
    char ip[64];
    snprintf(ip, sizeof ip, "%s", cfg.peer);
    char *c = strchr(ip, ':');
    if (c) { *c = 0; target.sin_port = htons(atoi(c + 1)); }
    if (!inet_aton(ip, &target.sin_addr)) { fprintf(stderr, "peer must be an IP address\n"); return 2; }
  }
  base_right = cfg.right;
  dsp_want.latency_ms = cfg.latency_ms;
  logmsg("%s, playing the %s channel", cfg.leader ? "leader" : "follower", cfg.right ? "right" : "left");
  pthread_t th[4];
  int n = 0;
  pthread_create(&th[n++], NULL, net_thread, NULL);
  pthread_create(&th[n++], NULL, render_thread, NULL);
  if (cfg.leader) { pthread_create(&th[n++], NULL, bt_thread, NULL); pthread_create(&th[n++], NULL, ap_thread, NULL); }
  int64_t ping_at = now_ns(), slow_at = ping_at, stat_at = ping_at;
  int pings = 0, last_vol = -1, was_alive = 0;
  while (!quit) {
    sleep_ms(10);
    int64_t t = now_ns();
    if (!cfg.leader) {
      ask_for_missing();
      int alive = peer_alive();
      if (was_alive && !alive) { logmsg("lost the leader, searching"); have_peer = 0; pings = 0; q_forget(); }
      was_alive = alive;
      if (t >= ping_at) {
        hdr_t h = {.magic = MAGIC, .id = pair_id, .type = P_PING, .volume = -1};
        h.t1 = now_ns();
        send_to(have_peer ? &peer : &target, &h, sizeof h);
        ping_at = t + (!have_peer ? 500 : pings++ < 40 ? 30 : 200) * MS;
      }
    } else if (have_peer && was_alive && !peer_alive()) { logmsg("other speaker is gone, playing both channels here"); was_alive = 0; }
    else if (peer_alive()) was_alive = 1;
    if (t - slow_at > 200 * MS) {
      slow_at = t;
      amp_poll();
      if (cfg.leader) volume_now = mixer_get();
      else if (volume_now >= 0 && volume_now != last_vol) { last_vol = volume_now; mixer_set(last_vol); }
    }
    if (cfg.verbose && t - stat_at > 10 * SEC) {
      stat_at = t;
      logmsg("error %.3f ms, chip %.1f ppm, clock skew %.1f ppm, lost %u, asked %u, resent %u, resync %u, underrun %u",
             show_err / 1e6, show_ppm, clk_skew * 1e6, stat_missing, stat_nacks, stat_resent, stat_resync, stat_xrun);
    }
  }
  for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
  amp_wanted = 0;
  amp_poll();
  return 0;
}
