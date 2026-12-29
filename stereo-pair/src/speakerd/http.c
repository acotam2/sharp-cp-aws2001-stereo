/* Web server: the page (www/index.html) and the API it uses. See docs/API.md. */
#include "speakerd.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define CONNS 24
#define MAXREQ 8192
typedef struct { int fd; size_t n, at; char *in, *out; size_t len; int64_t since; int body_fd; } conn_t;
static conn_t cs[CONNS];
static int ls = -1;
static const int hz[BANDS] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

int http_open(void) {
  int one = 1, ports[2] = {env_int("HTTP_PORT", 80), 8080};
  for (int i = 0; i < CONNS; i++) cs[i].fd = cs[i].body_fd = -1;
  for (int i = 0; i < 2; i++) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(ports[i])};
    ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (!bind(ls, (void *)&a, sizeof a) && !listen(ls, 16)) {
      char p[8];
      snprintf(p, sizeof p, "%d", ports[i]);
      setenv("HTTP_PORT", p, 1);
      logmsg("web page on port %s", p);
      char f[300];
      snprintf(f, sizeof f, "%s/port", dir_run);
      write_file(f, p, strlen(p));
      return 0;
    }
    close(ls);
    ls = -1;
  }
  logmsg("cannot open the web server");
  return -1;
}
static void drop(conn_t *c) {
  if (c->fd >= 0) close(c->fd);
  if (c->body_fd >= 0) close(c->body_fd);
  free(c->in); free(c->out);
  memset(c, 0, sizeof *c);
  c->fd = c->body_fd = -1;
}
static void respond(conn_t *c, int code, const char *type, const char *extra, const char *body, size_t n) {
  static const struct { int c; const char *t; } T[] = {{200, "OK"}, {202, "Accepted"}, {302, "Found"}, {400, "Bad Request"}, {403, "Forbidden"}, {404, "Not Found"}, {405, "Method Not Allowed"}, {409, "Conflict"}, {413, "Too Large"}, {415, "Unsupported Media Type"}, {503, "Unavailable"}};
  const char *t = "";
  for (size_t i = 0; i < sizeof T / sizeof *T; i++) if (T[i].c == code) t = T[i].t;
  sbuf b = {0};
  sb(&b, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n"
         "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
         "Content-Security-Policy: default-src 'self' 'unsafe-inline' data:\r\n%s\r\n", code, t, type, n, extra ? extra : "");
  c->out = malloc(b.n + n);
  if (!c->out || !b.p) { free(b.p); drop(c); return; }
  memcpy(c->out, b.p, b.n);
  memcpy(c->out + b.n, body, n);
  c->len = b.n + n; c->at = 0;
  c->since = now_ms();
  free(b.p);
}
static void send_json(conn_t *c, int code, sbuf *b) { respond(c, code, "application/json; charset=utf-8", NULL, b->p ? b->p : "{}", b->p ? b->n : 2); free(b->p); }
static void fail(conn_t *c, int code, const char *id, const char *text) {
  sbuf b = {0};
  sb(&b, "{\"error\":\"%s\",\"message\":\"%s\"}", id, text);
  send_json(c, code, &b);
}

/* ---- reading */
static const char *role_name(void) { return role == ROLE_LEADER ? "leader" : role == ROLE_FOLLOWER ? "follower" : "undecided"; }
static void address(sbuf *b) { char h[64]; host_name(h, ROLE_LEADER); sb(b, ",\"address\":\"%s.local\"", h); }
static void info(sbuf *b) {
  sb(b, "{\"product\":\"sharpstereo\",\"api\":%d,\"version\":\"%s\",\"id\":\"%s\",\"role\":\"%s\",\"name\":", API_VERSION, version, my_id, role_name());
  sb_str(b, S.name);
  address(b);
  if (role != ROLE_LEADER && leader_reachable) sb(b, ",\"leader\":\"http://%s/\"", peer_ip);
  sb(b, "}");
}
static void state(sbuf *b) {
  static const char *const src[] = {"null", "\"bluetooth\"", "\"airplay\""}, *const net[] = {"offline", "connecting", "home", "standalone", "home"};
  const char *job[] = {"none", "running", "ok", "failed"};
  int n = net_state, follower = role == ROLE_FOLLOWER;
  sb(b, "{\"api\":%d,\"version\":\"%s\",\"id\":\"%s\",\"role\":\"%s\",\"revision\":%u,\"name\":", API_VERSION, version, my_id, role_name(), S.rev);
  sb_str(b, S.name);
  address(b);
  sb(b, ",\"mode\":\"%s\",\"network\":{\"state\":\"%s\",\"ip\":", S.mode == MODE_LOCAL ? "local" : "standalone",
     n == NET_JOINED ? "standalone" : n == NET_AP && net_fallback ? "fallback" : net[n]);
  if (net_ip[0]) sb(b, "\"%s\"", net_ip); else sb(b, "null");
  sb(b, "},\"home\":{\"configured\":%s,\"ssid\":", home_known() ? "true" : "false");
  if (home_known()) sb_str(b, (char *)S.home_ssid); else sb(b, "null");
  if (home_error[0]) sb(b, ",\"last_error\":\"%s\"", home_error); else sb(b, ",\"last_error\":null");
  sb(b, "},\"standalone\":{\"ssid\":"); sb_str(b, S.ap_name);
  sb(b, ",\"default_password\":%s}", S.ap_default ? "true" : "false");
  sb(b, ",\"wifi_job\":{\"state\":\"%s\"", job[wifi_job.state]);
  if (wifi_job.state) { sb(b, ",\"ssid\":"); sb_str(b, (char *)wifi_job.ssid); sb(b, ",\"seconds_ago\":%d", (int)((now_ms() - wifi_job.at) / 1000)); }
  if (wifi_job.state == 3) sb(b, ",\"error\":\"%s\"", wifi_job.error);
  sb(b, "},\"other_speaker\":{\"known\":%s,\"online\":%s", follower || peer_known ? "true" : "false", peer_online ? "true" : "false");
  if (peer_online) sb(b, ",\"id\":\"%s\",\"ip\":\"%s\",\"version\":\"%s\",\"in_sync\":%s", peer_id, peer_ip, peer_version, follower || peer_rev == S.rev ? "true" : "false");
  sb(b, "},\"playing\":%s,\"sound\":{\"eq_enabled\":%s,\"frequencies_hz\":[", follower ? "null" : src[playing % 3], S.eq_on ? "true" : "false");
  for (int i = 0; i < BANDS; i++) sb(b, "%s%d", i ? "," : "", hz[i]);
  sb(b, "],\"gains_db\":[");
  for (int i = 0; i < BANDS; i++) sb(b, "%s%.1f", i ? "," : "", S.gain[i] / 10.0);
  sb(b, "],\"max_gain_db\":10,\"balance\":%d,\"swap\":%s,\"bluetooth_delay_ms\":%d,\"airplay_delay_ms\":%d,\"max_presets\":%d,\"presets\":[", S.balance, S.swap ? "true" : "false", S.latency_ms, S.airplay_ms, PRESETS);
  for (int i = 0; i < S.presets_n; i++) {
    sb(b, "%s{\"name\":", i ? "," : ""); sb_str(b, S.preset[i].name);
    sb(b, ",\"gains_db\":[");
    for (int k = 0; k < BANDS; k++) sb(b, "%s%.1f", k ? "," : "", S.preset[i].gain[k] / 10.0);
    sb(b, "]}");
  }
  sb(b, "]},\"problems\":[");
  const char *sep = "";
#define PROBLEM(when, id) if (when) { sb(b, "%s\"%s\"", sep, id); sep = ","; }
  PROBLEM(audio_error, "sound-not-working")
  PROBLEM(audio_no_bt, "bluetooth-not-connected-to-pair")
  PROBLEM(net_fallback, "home-wifi-unavailable")
  PROBLEM(S.mode == MODE_STANDALONE && net_state == NET_HOME && !follower, "own-network-failed")
  PROBLEM(peer_missing(), "second-speaker-missing")
  PROBLEM(follower && !leader_reachable, "first-speaker-missing")
  PROBLEM(peer_online && strcmp(peer_version, version), "different-versions")
  PROBLEM(S.ap_default, "default-password")
  PROBLEM(phone_stuck, "phone-still-connected")
  PROBLEM(!led_known(), "led-unknown")
  sb(b, "]}");
}
static void network_list(sbuf *b) {
  sb(b, "{\"scanning\":%s,\"seconds_ago\":", scan_busy ? "true" : "false");
  if (networks_at) sb(b, "%d", (int)((now_ms() - networks_at) / 1000)); else sb(b, "null");
  sb(b, ",\"networks\":[");
  for (int i = 0; i < networks_n; i++) {
    sb(b, "%s{\"ssid\":", i ? "," : ""); sb_str(b, networks[i].ssid);
    sb(b, ",\"signal_dbm\":%d,\"secure\":%s,\"supported\":%s,\"5ghz\":%s}", networks[i].signal, networks[i].secure ? "true" : "false", networks[i].usable ? "true" : "false", networks[i].ghz5 ? "true" : "false");
  }
  sb(b, "]}");
}

/* ---- changing. Each returns NULL, or an error id with a text in *why; nothing is changed on an error. */
static const char *why;
static int code;
static const char *bad(int c, const char *id, const char *text) { code = c; why = text; return id; }

static const char *gains_from(json *v, int gain[BANDS]) {
  int i = 0;
  if (v->type != J_ARR) return bad(400, "bad-value", "gains_db must be a list.");
  for (json *g = v->child; g; g = g->next, i++) {
    if (g->type != J_NUM || i >= BANDS || g->num < -10 || g->num > 10) return bad(400, "bad-value", "gains_db must hold 9 numbers from -10 to 10.");
    gain[i] = (int)(g->num * 10 + (g->num < 0 ? -0.5 : 0.5));
  }
  if (i != BANDS) return bad(400, "bad-value", "gains_db must hold 9 numbers from -10 to 10.");
  return NULL;
}
static const char *set_preset(json *j, int del) {
  json *s = json_get(j, "name"), *v = json_get(j, "gains_db"), *r = json_get(j, "replace");
  preset_t p = {0};
  int i = 0;
  if (!s || s->type != J_STR || !preset_name_ok(s->str)) return bad(400, "bad-preset-name", "Choose a name of up to 32 letters. Accented letters count as two.");
  while (i < S.presets_n && strcmp(S.preset[i].name, s->str)) i++;
  if (del) {
    if (i == S.presets_n) return bad(404, "no-such-preset", "There is no preset with that name.");
    memmove(&S.preset[i], &S.preset[i + 1], (S.presets_n - i - 1) * sizeof *S.preset);
    memset(&S.preset[--S.presets_n], 0, sizeof *S.preset);
  } else {
    strcpy(p.name, s->str);
    memcpy(p.gain, S.gain, sizeof p.gain);
    if (v) { const char *e = gains_from(v, p.gain); if (e) return e; }
    if (r && r->type != J_BOOL) return bad(400, "bad-value", "replace must be true or false.");
    if (i < S.presets_n && !memcmp(p.gain, S.preset[i].gain, sizeof p.gain)) return NULL; /* the same again */
    if (i < S.presets_n && !(r && r->num)) return bad(409, "preset-exists", "There is already a preset with that name.");
    if (i == PRESETS) return bad(409, "presets-full", "There is no room for more presets. Delete one first.");
    S.preset[i] = p;
    if (i == S.presets_n) S.presets_n++;
  }
  settings_changed(1); /* the second speaker sees the new revision within a second and fetches it */
  return NULL;
}
static const char *set_sound(json *j) {
  settings_t n = S;
  json *v;
  for (json *c = j->child; c; c = c->next) {
    static const char *const ok[] = {"eq_enabled", "gains_db", "balance", "swap", "bluetooth_delay_ms", "airplay_delay_ms", "name"};
    size_t i = 0;
    while (i < 7 && strcmp(ok[i], c->key)) i++;
    if (i == 7) return bad(400, "unknown-setting", "There is no setting with that name.");
  }
  if ((v = json_get(j, "eq_enabled"))) { if (v->type != J_BOOL) return bad(400, "bad-value", "eq_enabled must be true or false."); n.eq_on = v->num; }
  if ((v = json_get(j, "swap"))) { if (v->type != J_BOOL) return bad(400, "bad-value", "swap must be true or false."); n.swap = v->num; }
  if ((v = json_get(j, "balance"))) { if (v->type != J_NUM || v->num < -100 || v->num > 100) return bad(400, "bad-value", "balance must be -100 to 100."); n.balance = v->num; }
  if ((v = json_get(j, "bluetooth_delay_ms"))) { if (v->type != J_NUM || v->num < 60 || v->num > 500) return bad(400, "bad-value", "bluetooth_delay_ms must be 60 to 500."); n.latency_ms = v->num; }
  if ((v = json_get(j, "airplay_delay_ms"))) { if (v->type != J_NUM || v->num < 300 || v->num > 2000) return bad(400, "bad-value", "airplay_delay_ms must be 300 to 2000."); n.airplay_ms = v->num; }
  if ((v = json_get(j, "gains_db"))) { const char *e = gains_from(v, n.gain); if (e) return e; }
  int named = 0;
  if ((v = json_get(j, "name"))) {
    if (v->type != J_STR || !v->str[0] || strlen(v->str) > 40 || !valid_utf8(v->str) || strpbrk(v->str, "\"\\\n\r\t")) return bad(400, "bad-value", "The name must be 1 to 40 characters without quotes.");
    for (char *p = v->str; *p; p++) if ((uint8_t)*p < 0x20) return bad(400, "bad-value", "The name must be 1 to 40 characters without quotes.");
    named = strcmp(n.name, v->str);
    snprintf(n.name, sizeof n.name, "%s", v->str);
  }
  if (!memcmp(&n, &S, sizeof n)) return NULL;
  int delay = n.airplay_ms != S.airplay_ms;
  S = n;
  settings_changed(0);
  audio_settings();
  if (delay && !named) audio_airplay_restart();
  if (named) { audio_name(); mdns_network(); }
  return NULL;
}
static const char *key_from(const char *pw, const uint8_t *ssid, int len, char out[65]) {
  size_t n = strlen(pw);
  if (n == 64 && strspn(pw, "0123456789abcdefABCDEF") == 64) { strcpy(out, pw); return NULL; }
  if (n < 8 || n > 63) return bad(400, "bad-password", "A Wi-Fi password has 8 to 63 characters.");
  wifi_key(pw, ssid, len, out);
  return NULL;
}
static int without_other(json *j) { json *f = json_get(j, "even_if_other_speaker_is_off"); return peer_online || (f && f->type == J_BOOL && f->num); }
static const char *set_wifi(json *j) {
  json *s = json_get(j, "ssid"), *p = json_get(j, "password");
  char key[65];
  if (!s || s->type != J_STR || !s->str[0] || strlen(s->str) > 32) return bad(400, "bad-network-name", "Choose or type a network name of up to 32 characters.");
  if (p && p->type != J_STR && p->type != J_NULL) return bad(400, "bad-password", "The password must be text.");
  if (wifi_job.state == 1) return bad(409, "busy", "The speakers are already trying a network.");
  int len = strlen(s->str), secure = 1, seen = 0, usable = 1;
  for (int i = 0; i < networks_n; i++) if (!strcmp(networks[i].ssid, s->str)) { seen = 1; secure = networks[i].secure; usable = networks[i].usable; }
  if (!usable) return bad(400, "unsupported-network", "The speakers can only join WPA2 networks with a password, or open ones.");
  if (!p || p->type == J_NULL) {
    if (S.home_len != len || memcmp(S.home_ssid, s->str, len) || !S.home_key[0]) return bad(400, "password-needed", "This network needs its password.");
    strcpy(key, S.home_key);
  } else if (!p->str[0]) {
    if (seen && secure) return bad(400, "password-needed", "This network needs its password.");
    strcpy(key, "open");
  } else { const char *e = key_from(p->str, (uint8_t *)s->str, len, key); if (e) return e; }
  if (len == (int)strlen(S.ap_name) && !strcmp(S.ap_name, s->str)) return bad(400, "own-network", "That is the speakers' own network. Choose your router's network.");
  if (!without_other(j)) return bad(409, "second-speaker-offline", "The second speaker isn't connected, so it would not learn about this network. Wait until it is, or go on without it.");
  peer_push_candidate((uint8_t *)s->str, len, key);
  net_try((uint8_t *)s->str, len, key, 1500);
  code = 202;
  return NULL;
}
static const char *set_own(json *j) {
  json *s = json_get(j, "ssid"), *p = json_get(j, "password");
  char name[33], key[65];
  if (s && s->type != J_STR) return bad(400, "bad-network-name", "The name must be text.");
  snprintf(name, sizeof name, "%s", s ? s->str : S.ap_name);
  if (!name[0] || (s && strlen(s->str) > 32) || name[0] == ' ' || name[strlen(name) - 1] == ' ') return bad(400, "bad-network-name", "The name must be 1 to 32 letters, digits or spaces.");
  for (char *q = name; *q; q++) if (*q < ' ' || *q > '~') return bad(400, "bad-network-name", "The name must be 1 to 32 plain letters, digits or spaces.");
  if (!p || p->type != J_STR || strlen(p->str) < 8 || strlen(p->str) > 63) return bad(400, "bad-password", "Choose a password of 8 to 63 characters.");
  for (char *q = p->str; *q; q++) if (*q < ' ' || *q > '~') return bad(400, "bad-password", "Use plain letters, digits and signs without accents.");
  if (!strcmp(p->str, "sharpstereo")) return bad(400, "bad-password", "Choose a password other than the standard one.");
  if (home_known() && S.home_len == (int)strlen(name) && !memcmp(S.home_ssid, name, S.home_len)) return bad(400, "bad-network-name", "That is the name of your home network.");
  if (!without_other(j)) return bad(409, "second-speaker-offline", "The second speaker isn't connected, so it would not learn the new password. Wait until it is, or go on without it.");
  wifi_key(p->str, name, strlen(name), key);
  strcpy(S.ap_name, name); strcpy(S.ap_key, key); S.ap_default = 0;
  settings_changed(1);
  peer_push(); /* still sealed with the old key */
  if (net_state == NET_AP) { int fb = net_fallback; net_replan(1500); net_fallback = fb; }
  code = 202;
  return NULL;
}

static int host_ok(const char *h) { /* stops web sites from reaching the speaker under a name of their own */
  char b[80];
  size_t n = strcspn(h, ":\r\n");
  struct in_addr a;
  if (!n || n >= sizeof b) return 0;
  memcpy(b, h, n); b[n] = 0;
  if (inet_aton(b, &a) || !strchr(b, '.')) return 1;
  for (const char *const *p = (const char *const[]){".local", ".lan", ".home", ".home.arpa", ".internal", NULL}; *p; p++) if (n > strlen(*p) && !strcasecmp(b + n - strlen(*p), *p)) return 1;
  return 0;
}
static const char *header(const char *req, const char *name) {
  size_t n = strlen(name);
  for (const char *p = strstr(req, "\r\n"); p && p[2] != '\r'; p = strstr(p + 2, "\r\n"))
    if (!strncasecmp(p + 2, name, n) && p[2 + n] == ':') { p += 3 + n; while (*p == ' ') p++; return p; }
  return "";
}
static void report(conn_t *c) {
  char p[300], *argv[] = {"sh", "./report.sh", NULL}, run[280], conf[280], *env[] = {run, conf, NULL};
  snprintf(run, sizeof run, "RUN=%s", dir_run);
  snprintf(conf, sizeof conf, "CONFIG_DIR=%s", dir_conf);
  snprintf(p, sizeof p, "%s/report", dir_run);
  /* the script writes the file to its output; c->body_fd is copied to the browser as it comes */
  if (spawn(argv, env, &c->body_fd, "report.log", 1) < 0) { fail(c, 503, "busy", "Try again in a moment."); return; }
  fcntl(c->body_fd, F_SETFL, O_NONBLOCK);
  const char *h = "HTTP/1.1 200 OK\r\nContent-Type: application/x-tar\r\nContent-Disposition: attachment; filename=\"speaker-report.tar\"\r\nConnection: close\r\n\r\n";
  c->out = malloc(16384);
  if (!c->out) { drop(c); return; }
  c->len = strlen(h); c->at = 0;
  memcpy(c->out, h, c->len);
  c->since = now_ms() + 60000;
}

static void handle(conn_t *c, char *body) {
  char m[8] = "", path[200] = "";
  sscanf(c->in, "%7s %199s", m, path);
  path[strcspn(path, "?")] = 0;
  int get = !strcmp(m, "GET"), change = !strcmp(m, "POST") || !strcmp(m, "PUT") || !strcmp(m, "DELETE");
  sbuf b = {0};
  if (!host_ok(header(c->in, "Host"))) { fail(c, 403, "wrong-host", "Open the speaker by its IP address or its .local address."); return; }
  if (!get && !change) { fail(c, 405, "method", "Use GET, POST or DELETE."); return; }
  if (strncmp(path, "/api/", 5)) {
    if (!get) { fail(c, 405, "method", "Use GET."); return; }
    if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
      if (role != ROLE_LEADER && leader_reachable) {
        char l[60];
        snprintf(l, sizeof l, "Location: http://%s/\r\n", peer_ip);
        respond(c, 302, "text/plain", l, "", 0);
        return;
      }
      char p[300], *page = malloc(131072);
      snprintf(p, sizeof p, "%s/www/index.html", dir_prog);
      int n = page ? read_file(p, page, 131072) : -1;
      if (n > 0) respond(c, 200, "text/html; charset=utf-8", NULL, page, n); else fail(c, 404, "no-page", "The page file is missing.");
      free(page);
    } else fail(c, 404, "not-found", "There is nothing at this address.");
    return;
  }
  const char *a = path + 5;
  if (!strcmp(a, "v1/info") && get) { info(&b); send_json(c, 200, &b); return; }
  if (!strcmp(a, "v1/state") && get) { state(&b); send_json(c, 200, &b); return; }
  if (!strcmp(a, "v1/networks") && get) { network_list(&b); send_json(c, 200, &b); return; }
  if (!strcmp(a, "v1/report") && get) { report(c); return; }
  static const char *const all[] = {"v1/info", "v1/state", "v1/networks", "v1/report", "v1/sound", "v1/mode", "v1/wifi", "v1/standalone", "v1/networks/scan", "v1/identify", "v1/bluetooth/release", "v1/role", "v1/sound/presets"};
  size_t i = 0;
  while (i < sizeof all / sizeof *all && strcmp(all[i], a)) i++;
  if (i == sizeof all / sizeof *all) { fail(c, 404, "not-found", "There is nothing at this address."); return; }
  if (get || i < 4) { fail(c, 405, "method", "This address needs another method."); return; }
  /* browsers only let another web site send this type after asking us, and we never agree */
  if (strncasecmp(header(c->in, "Content-Type"), "application/json", 16)) { fail(c, 415, "content-type", "Send Content-Type: application/json."); return; }
  json *j = json_parse(*body ? body : "{}"), *v;
  if (!j || j->type != J_OBJ) { json_free(j); fail(c, 400, "bad-json", "The request is not a JSON object."); return; }
  const char *e = NULL;
  int del = !strcmp(m, "DELETE");
  code = 200;
  if (del && strcmp(a, "v1/wifi") && strcmp(a, "v1/sound/presets")) e = bad(405, "method", "Only the home Wi-Fi and presets can be deleted.");
  else if (!strcmp(a, "v1/role")) {
    v = json_get(j, "role");
    if (!v || v->type != J_STR || (strcmp(v->str, "leader") && strcmp(v->str, "follower"))) e = bad(400, "bad-value", "role must be leader or follower.");
    else { int r = !strcmp(v->str, "leader") ? ROLE_LEADER : ROLE_FOLLOWER; if (r != role) { role_save(r); peer_known_save(0); do_restart(1000); } code = 202; }
  } else if (!strcmp(a, "v1/identify")) {
    v = json_get(j, "speaker");
    if (v && v->type == J_STR && !strcmp(v->str, "other")) { if (role == ROLE_LEADER) peer_identify(); } else led_show("identify", 4000);
  } else if (role != ROLE_LEADER) {
    char t[120];
    snprintf(t, sizeof t, leader_reachable ? "Send this to the first speaker at http://%s/." : "This is the second speaker, and it can't find the first one.", peer_ip);
    json_free(j);
    fail(c, 409, "not-leader", t);
    return;
  } else if (!strcmp(a, "v1/sound")) e = set_sound(j);
  else if (!strcmp(a, "v1/sound/presets")) e = set_preset(j, del);
  else if (!strcmp(a, "v1/mode")) {
    v = json_get(j, "mode");
    if (!v || v->type != J_STR || (strcmp(v->str, "local") && strcmp(v->str, "standalone"))) e = bad(400, "bad-value", "mode must be local or standalone.");
    else if (do_mode(!strcmp(v->str, "local") ? MODE_LOCAL : MODE_STANDALONE)) e = bad(409, "no-home-wifi", "Choose your home Wi-Fi first.");
    else code = 202;
  } else if (!strcmp(a, "v1/wifi") && del) {
    S.home_len = 0; S.home_key[0] = 0; memset(S.home_ssid, 0, sizeof S.home_ssid); home_error[0] = 0;
    memset(&wifi_job, 0, sizeof wifi_job);
    int was = S.mode;
    S.mode = MODE_STANDALONE;
    settings_changed(1);
    peer_push();
    if (was == MODE_LOCAL) net_replan(1500);
    code = 202;
  } else if (!strcmp(a, "v1/wifi")) e = set_wifi(j);
  else if (!strcmp(a, "v1/standalone")) e = set_own(j);
  else if (!strcmp(a, "v1/networks/scan")) { if (net_scan()) e = bad(409, "busy", "The speakers are changing networks. Try again in a moment."); else code = 202; }
  else if (!strcmp(a, "v1/bluetooth/release")) do_pairing();
  json_free(j);
  if (e) { fail(c, code, e, why); return; }
  int cc = code;
  state(&b);
  send_json(c, cc, &b);
}
static void readable(conn_t *c) {
  ssize_t n = recv(c->fd, c->in + c->n, MAXREQ - c->n, 0);
  if (n <= 0) { if (n == 0 || errno != EAGAIN) drop(c); return; }
  c->n += n;
  c->in[c->n] = 0;
  char *end = strstr(c->in, "\r\n\r\n");
  if (!end) { if (c->n >= MAXREQ) fail(c, 413, "too-large", "The request is too large."); return; }
  end[2] = 0; /* header() must not read into the body */
  char *cl = (char *)header(c->in, "Content-Length");
  long want = *cl ? strtol(cl, NULL, 10) : 0;
  size_t head = end + 4 - c->in;
  end[2] = '\r';
  if (want < 0 || head + want > MAXREQ) { fail(c, 413, "too-large", "The request is too large."); return; }
  if (c->n < head + want) return;
  c->in[head + want] = 0;
  end[3] = 0;
  handle(c, c->in + head);
}
int http_fds(struct pollfd *p, int max) {
  int n = 0;
  if (ls >= 0 && n < max) p[n++] = (struct pollfd){ls, POLLIN, 0};
  for (int i = 0; i < CONNS && n < max; i++) {
    conn_t *c = &cs[i];
    if (c->fd < 0) continue;
    if (!c->out) p[n++] = (struct pollfd){c->fd, POLLIN, 0};
    else if (c->at < c->len) p[n++] = (struct pollfd){c->fd, POLLOUT, 0};
    else if (c->body_fd >= 0) p[n++] = (struct pollfd){c->body_fd, POLLIN, 0};
  }
  return n;
}
static void writable(conn_t *c) {
  ssize_t n = send(c->fd, c->out + c->at, c->len - c->at, MSG_NOSIGNAL);
  if (n < 0) { if (errno != EAGAIN) drop(c); return; }
  c->at += n;
  if (c->at < c->len || c->body_fd >= 0) return;
  shutdown(c->fd, SHUT_WR);
  drop(c);
}
void http_ready(struct pollfd *p, int n) {
  for (int k = 0; k < n; k++) {
    if (!p[k].revents) continue;
    if (p[k].fd == ls) {
      int f = accept4(ls, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC), i, old = 0;
      if (f < 0) continue;
      for (i = 0; i < CONNS && cs[i].fd >= 0; i++) if (cs[i].since < cs[old].since) old = i;
      if (i == CONNS) { drop(&cs[old]); i = old; } /* full: the longest waiting one makes room */
      cs[i].fd = f; cs[i].since = now_ms();
      if (!(cs[i].in = malloc(MAXREQ + 1))) drop(&cs[i]);
      continue;
    }
    for (int i = 0; i < CONNS; i++) {
      conn_t *c = &cs[i];
      if (c->fd < 0) continue;
      if (c->fd == p[k].fd) { if (c->out) writable(c); else readable(c); break; }
      if (c->body_fd >= 0 && c->body_fd == p[k].fd) {
        ssize_t r = read(c->body_fd, c->out, 16384);
        if (r > 0) { c->len = r; c->at = 0; } else if (r == 0) drop(c);
        break;
      }
    }
  }
}
void http_poll(void) { int64_t t = now_ms(); for (int i = 0; i < CONNS; i++) if (cs[i].fd >= 0 && t - cs[i].since > 15000) drop(&cs[i]); }
