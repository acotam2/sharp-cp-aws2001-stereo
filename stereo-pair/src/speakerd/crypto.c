/* SHA-1, HMAC, PBKDF2 (Wi-Fi keys) and ChaCha20 (messages between the two speakers). */
#include "speakerd.h"
#include <string.h>

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
typedef struct { uint32_t h[5]; uint64_t len; uint8_t b[64]; } sha_t;
static void sha_block(uint32_t *h, const uint8_t *p) {
  uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) f = (b & c) | (~b & d), k = 0x5a827999;
    else if (i < 40) f = b ^ c ^ d, k = 0x6ed9eba1;
    else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8f1bbcdc;
    else f = b ^ c ^ d, k = 0xca62c1d6;
    uint32_t t = ROL(a, 5) + f + e + k + w[i];
    e = d; d = c; c = ROL(b, 30); b = a; a = t;
  }
  h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
static void sha_init(sha_t *s) { static const uint32_t i[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0}; memcpy(s->h, i, 20); s->len = 0; }
static void sha_add(sha_t *s, const void *data, size_t n) {
  const uint8_t *p = data;
  while (n--) { s->b[s->len++ % 64] = *p++; if (s->len % 64 == 0) sha_block(s->h, s->b); }
}
static void sha_end(sha_t *s, uint8_t out[20]) {
  uint64_t bits = s->len * 8;
  uint8_t c = 0x80, l[8];
  sha_add(s, &c, 1);
  for (c = 0; s->len % 64 != 56;) sha_add(s, &c, 1);
  for (int i = 0; i < 8; i++) l[i] = bits >> (56 - 8 * i);
  sha_add(s, l, 8);
  for (int i = 0; i < 20; i++) out[i] = s->h[i / 4] >> (24 - 8 * (i % 4));
}
void sha1(const void *data, size_t n, uint8_t out[20]) { sha_t s; sha_init(&s); sha_add(&s, data, n); sha_end(&s, out); }

typedef struct { sha_t in, out; } hmac_t; /* states after the padded key, so PBKDF2 stays quick */
static void hmac_key(hmac_t *m, const void *key, size_t n) {
  uint8_t k[64] = {0}, x[64];
  if (n > 64) sha1(key, n, k); else memcpy(k, key, n);
  for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x36;
  sha_init(&m->in); sha_add(&m->in, x, 64);
  for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x5c;
  sha_init(&m->out); sha_add(&m->out, x, 64);
}
static void hmac(const hmac_t *m, const void *a, size_t an, uint8_t out[20]) {
  sha_t s = m->in;
  sha_add(&s, a, an); sha_end(&s, out);
  s = m->out;
  sha_add(&s, out, 20); sha_end(&s, out);
}
void wifi_key(const char *password, const void *ssid, size_t len, char hex[65]) {
  hmac_t m;
  uint8_t out[40], salt[40], u[20];
  hmac_key(&m, password, strlen(password));
  if (len > 32) len = 32;
  memcpy(salt, ssid, len);
  for (int b = 0; b < 2; b++) {
    salt[len] = salt[len + 1] = salt[len + 2] = 0; salt[len + 3] = b + 1;
    hmac(&m, salt, len + 4, u);
    memcpy(out + 20 * b, u, 20);
    for (int i = 1; i < 4096; i++) { hmac(&m, u, 20, u); for (int j = 0; j < 20; j++) out[20 * b + j] ^= u[j]; }
  }
  to_hex(hex, out, 32);
}

static void chacha(const uint8_t key[32], const uint8_t nonce[12], uint8_t *p, size_t n) {
  uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}, x[16];
  memcpy(s + 4, key, 32); s[12] = 1; memcpy(s + 13, nonce, 12);
  for (size_t at = 0; at < n; at += 64, s[12]++) {
    memcpy(x, s, 64);
#define Q(a, b, c, d) x[a] += x[b]; x[d] = ROL(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = ROL(x[b] ^ x[c], 12); \
                      x[a] += x[b]; x[d] = ROL(x[d] ^ x[a], 8); x[c] += x[d]; x[b] = ROL(x[b] ^ x[c], 7);
    for (int i = 0; i < 10; i++) { Q(0, 4, 8, 12) Q(1, 5, 9, 13) Q(2, 6, 10, 14) Q(3, 7, 11, 15) Q(0, 5, 10, 15) Q(1, 6, 11, 12) Q(2, 7, 8, 13) Q(3, 4, 9, 14) }
    for (int i = 0; i < 16; i++) x[i] += s[i];
    for (size_t i = 0; i < 64 && at + i < n; i++) p[at + i] ^= ((uint8_t *)x)[i];
  }
}
/* message = "SPC1", nonce 12, encrypted text, HMAC-SHA1 of all of that */
static void keys(const char *key, uint8_t enc[40], hmac_t *mac) {
  hmac_t m;
  uint8_t k[20];
  hmac_key(&m, key, strlen(key));
  hmac(&m, "speakers enc 1", 14, enc);
  hmac(&m, "speakers enc 2", 14, enc + 20);
  hmac(&m, "speakers mac", 12, k);
  hmac_key(mac, k, 20);
}
int seal(const char *key, const char *text, uint8_t *out, size_t max) {
  size_t n = strlen(text);
  uint8_t enc[40];
  hmac_t mac;
  if (n + 36 > max) return -1;
  keys(key, enc, &mac);
  memcpy(out, "SPC1", 4);
  random_bytes(out + 4, 12);
  memcpy(out + 16, text, n);
  chacha(enc, out + 4, out + 16, n);
  hmac(&mac, out, 16 + n, out + 16 + n);
  return n + 36;
}
int unseal(const char *key, const uint8_t *in, size_t n, char *text, size_t max) {
  uint8_t enc[40], tag[20], bad = 0;
  hmac_t mac;
  if (n < 36 || memcmp(in, "SPC1", 4) || n - 36 >= max) return -1;
  keys(key, enc, &mac);
  hmac(&mac, in, n - 20, tag);
  for (int i = 0; i < 20; i++) bad |= tag[i] ^ in[n - 20 + i];
  if (bad) return -1;
  n -= 36;
  memcpy(text, in + 16, n);
  chacha(enc, in + 4, (uint8_t *)text, n);
  text[n] = 0;
  return n;
}
