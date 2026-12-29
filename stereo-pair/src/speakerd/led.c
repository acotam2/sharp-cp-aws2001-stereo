/* The RGB LED. led.map says which file switches each colour:  R|G|B  PATH  ON  OFF
 * It lies next to the program; one in CONFIG_DIR goes first, for speakers that are wired differently. */
#include "speakerd.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct { char path[128], on[16], off[16]; int fd; } ch[3] = {{.fd = -1}, {.fd = -1}, {.fd = -1}};
static int known, last = -1;
static int64_t written_at, over_until, over_from;
static char over[16];

enum { R = 1, G = 2, B = 4, YELLOW = R | G, PURPLE = R | B, WHITE = 7 };
typedef struct { const char *name; struct { short colour, ms; } step[4]; } pattern_t; /* repeats; ms 0 = end */
static const pattern_t patterns[] = {
  {"local", {{G, 1000}}},
  {"standalone", {{B, 1000}}},
  {"local-busy", {{G, 500}, {0, 500}}},
  {"standalone-busy", {{B, 500}, {0, 500}}},
  {"local-alone", {{G, 2700}, {R, 300}}},
  {"standalone-alone", {{B, 2700}, {R, 300}}},
  {"fallback", {{YELLOW, 1000}, {0, 1000}}},
  {"searching", {{R, 500}, {0, 1500}}},
  {"error", {{R, 150}, {0, 150}}},
  {"refused", {{R, 250}, {0, 250}, {R, 250}, {0, 250}}},
  {"nohome", {{YELLOW, 200}, {0, 200}}},
  {"pairing", {{PURPLE, 250}, {0, 250}}},
  {"reset", {{R, 200}, {WHITE, 200}}},
  {"identify", {{WHITE, 200}, {0, 200}}},
  {"busy", {{WHITE, 1000}, {0, 1000}}},
  {"done", {{WHITE, 1000}}},
  {"off", {{0, 1000}}},
};
static const pattern_t *find(const char *n) {
  for (size_t i = 0; i < sizeof patterns / sizeof *patterns; i++) if (!strcmp(patterns[i].name, n)) return &patterns[i];
  return NULL;
}
static int load(const char *dir) {
  char p[300], t[2048], *save;
  int got = 0;
  snprintf(p, sizeof p, "%s/led.map", dir);
  if (read_file(p, t, sizeof t) <= 0) return 0;
  for (char *l = strtok_r(t, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
    char c, path[128], on[16], off[16];
    if (sscanf(l, "%c %127s %15s %15s", &c, path, on, off) != 4) continue;
    int i = c == 'R' ? 0 : c == 'G' ? 1 : c == 'B' ? 2 : -1;
    if (i < 0 || (strncmp(path, "/sys/", 5) && !getenv("LED_TEST"))) continue;
    strcpy(ch[i].path, path); strcpy(ch[i].on, on); strcpy(ch[i].off, off);
    got |= 1 << i;
  }
  return got == 7;
}
int led_known(void) { return known; }
void led_init(void) {
  known = load(dir_conf) || load(dir_prog);
  last = -1;
  for (int i = 0; i < 3; i++) {
    if (ch[i].fd >= 0) close(ch[i].fd);
    if (known && (ch[i].fd = open(ch[i].path, O_WRONLY | O_CLOEXEC)) < 0) { logmsg("light: cannot open %s", ch[i].path); known = 0; }
  }
}
static void put(int colour) {
  for (int i = 0; i < 3; i++) {
    const char *v = colour >> i & 1 ? ch[i].on : ch[i].off;
    if (pwrite(ch[i].fd, v, strlen(v), 0) < 0) {}
  }
}
static void draw(const pattern_t *p, int64_t t) {
  int total = 0, i, c = 0;
  for (i = 0; i < 4 && p->step[i].ms; i++) total += p->step[i].ms;
  int at = t % total;
  for (i = 0; i < 4 && p->step[i].ms; i++) { c = p->step[i].colour; if (at < p->step[i].ms) break; at -= p->step[i].ms; }
  /* the stock program also sets the LED when Bluetooth connects, so repeat ours now and then */
  if (c == last && t - written_at < 150) return;
  last = c; written_at = t;
  put(c);
}
void led_show(const char *signal, int ms) { snprintf(over, sizeof over, "%s", signal); over_from = now_ms(); over_until = over_from + ms; }
void led_poll(void) {
  static char shown[24];
  char n[24];
  int64_t t = now_ms();
  const char *mode = S.mode == MODE_LOCAL ? "local" : "standalone";
  if (t < over_until) strcpy(n, over);
  else if (audio_error) strcpy(n, "error");
  else if (role == ROLE_FOLLOWER && net_state >= NET_HOME && !leader_reachable) strcpy(n, "searching");
  else if (net_state < NET_HOME) snprintf(n, sizeof n, "%s-busy", mode);
  else if (net_fallback) strcpy(n, "fallback");
  else if (peer_missing()) snprintf(n, sizeof n, "%s-alone", mode);
  else strcpy(n, mode);
  if (strcmp(n, shown)) {
    char p[300];
    strcpy(shown, n);
    snprintf(p, sizeof p, "%s/led.now", dir_run); /* for the report, and for speakers whose LED isn't known */
    write_file(p, n, strlen(n));
    last = -1;
  }
  if (known) draw(find(n), t < over_until ? t - over_from : t);
}
int led_command(const char *signal) { /* for the installer, while speakerd isn't running */
  const pattern_t *p = find(signal);
  led_init();
  if (!known || !p) return 1;
  do { draw(p, now_ms()); usleep(50000); } while (p->step[1].ms);
  return 0;
}
