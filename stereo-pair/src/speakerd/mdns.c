/* Answers for this pair's address (host_name() in settings.c; with -2 on the follower) and announces the
 * _sharpstereo._tcp and _http._tcp services, so phones and apps find the speakers by name. */
#include "speakerd.h"
#include <arpa/inet.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static int s = -1, announces;
static int64_t next_at;
static const struct sockaddr_in *group(void) {
  static struct sockaddr_in g = {.sin_family = AF_INET};
  g.sin_port = htons(5353); g.sin_addr.s_addr = inet_addr("224.0.0.251");
  return &g;
}
int mdns_fd(void) { return s; }
static void host(char out[70]) { host_name(out, role); strcat(out, ".local"); }

typedef struct { uint8_t b[900]; int n; } msg_t;
static void u8(msg_t *m, int v) { if (m->n < (int)sizeof m->b) m->b[m->n++] = v; }
static void u16(msg_t *m, int v) { u8(m, v >> 8); u8(m, v); }
static void label(msg_t *m, const char *l) { int n = strlen(l); if (n > 63) n = 63; u8(m, n); while (n--) u8(m, *l++); }
static void name(msg_t *m, const char *first, const char *dotted) { /* first may hold dots and spaces */
  if (first) label(m, first);
  while (*dotted) { int n = strcspn(dotted, "."); u8(m, n); while (n--) u8(m, *dotted++); if (*dotted) dotted++; }
  u8(m, 0);
}
static int record(msg_t *m, const char *first, const char *dotted, int type, int flush, int ttl) {
  name(m, first, dotted); u16(m, type); u16(m, flush ? 0x8001 : 1); u16(m, 0); u16(m, ttl); u16(m, 0);
  return m->n;
}
static void close_len(msg_t *m, int at) { m->b[at - 2] = (m->n - at) >> 8; m->b[at - 1] = m->n - at; }
static void instance(char out[64]) { snprintf(out, 64, "%.50s%s", S.name, role == ROLE_LEADER ? "" : " (2)"); }

static void reply(const struct sockaddr_in *to, int id, const uint8_t *question, int qlen, int ttl) {
  static const char *const type[] = {"_sharpstereo._tcp.local", "_http._tcp.local"};
  msg_t m = {.n = 0};
  char h[70], inst[64], txt[40];
  int at;
  host(h);
  instance(inst);
  u16(&m, id); u16(&m, 0x8400); u16(&m, question ? 1 : 0); u16(&m, 8); u16(&m, 0); u16(&m, 0);
  if (question) for (int i = 0; i < qlen; i++) u8(&m, question[i]);
  at = record(&m, NULL, h, 1, 1, ttl);
  uint32_t ip = inet_addr(net_ip);
  for (int i = 0; i < 4; i++) u8(&m, ((uint8_t *)&ip)[i]);
  close_len(&m, at);
  at = record(&m, NULL, h, 47, 1, ttl); /* NSEC: there is no IPv6 address, so don't wait for one */
  name(&m, NULL, h); u8(&m, 0); u8(&m, 1); u8(&m, 0x40);
  close_len(&m, at);
  for (int i = 0; i < 2; i++) {
    at = record(&m, NULL, type[i], 12, 0, ttl); name(&m, inst, type[i]); close_len(&m, at);
    at = record(&m, inst, type[i], 33, 1, ttl); u16(&m, 0); u16(&m, 0); u16(&m, env_int("HTTP_PORT", 80)); name(&m, NULL, h); close_len(&m, at);
    at = record(&m, inst, type[i], 16, 1, ttl);
    snprintf(txt, sizeof txt, "api=/api/v%d", API_VERSION); label(&m, txt);
    snprintf(txt, sizeof txt, "role=%s", role == ROLE_LEADER ? "leader" : "follower"); label(&m, txt);
    close_len(&m, at);
  }
  sendto(s, m.b, m.n, 0, (const void *)to, sizeof *to);
}
void mdns_network(void) {
  if (s >= 0) close(s);
  s = -1;
  if (net_state < NET_HOME || role == ROLE_AUTO) return;
  int one = 1, ttl = 255;
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(5353)};
  struct ip_mreq r = {.imr_multiaddr = group()->sin_addr, .imr_interface.s_addr = inet_addr(net_ip)};
  s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); /* shairport-sync uses this port too */
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &r.imr_interface, sizeof r.imr_interface);
  if (bind(s, (void *)&a, sizeof a) < 0 || setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &r, sizeof r) < 0) {
    logmsg("cannot announce the name on this network"); close(s); s = -1; next_at = 0; return;
  }
  announces = 3; next_at = now_ms() + 300;
}
void mdns_readable(void) {
  uint8_t b[1500];
  struct sockaddr_in from;
  socklen_t fl = sizeof from;
  int n;
  while (s >= 0 && (n = recvfrom(s, b, sizeof b, 0, (void *)&from, &fl)) > 0) {
    if (n < 12 || b[2] & 0x80) continue;
    int q = b[4] << 8 | b[5], at = 12, mine = 0, first_len = 0;
    char h[70], inst[64], want[2][120];
    host(h);
    instance(inst);
    snprintf(want[0], 120, "%s._sharpstereo._tcp.local", inst);
    snprintf(want[1], 120, "%s._http._tcp.local", inst);
    while (q-- > 0 && at < n) {
      char d[300] = "";
      int len = 0, p = at, jumps = 0, end = 0;
      while (p < n && b[p]) {
        if ((b[p] & 0xc0) == 0xc0) { if (!end) end = p + 2; if (p + 1 >= n || ++jumps > 8) { p = n; break; } p = (b[p] & 0x3f) << 8 | b[p + 1]; continue; }
        int l = b[p++];
        if (l > 63 || p + l > n || len + l + 2 > (int)sizeof d) { p = n; break; }
        if (len) d[len++] = '.';
        memcpy(d + len, b + p, l); len += l; d[len] = 0; p += l;
      }
      if (p >= n) break;
      at = (end ? end : p + 1) + 4;
      if (at > n) break;
      if (!strcasecmp(d, h) || !strcasecmp(d, "_sharpstereo._tcp.local") || !strcasecmp(d, "_http._tcp.local") || !strcasecmp(d, want[0]) || !strcasecmp(d, want[1])) mine = 1;
      if (!first_len) first_len = at - 12;
    }
    if (!mine) continue;
    if (ntohs(from.sin_port) != 5353) reply(&from, b[0] << 8 | b[1], b + 12, first_len, 10); /* a simple resolver */
    else reply(group(), 0, NULL, 0, 120);
  }
}
void mdns_poll(void) {
  if (s >= 0 && announces > 0 && now_ms() >= next_at) { announces--; next_at = now_ms() + 1500; reply(group(), 0, NULL, 0, 120); }
}
