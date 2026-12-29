#include "speakerd.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static const char *skip(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }
static int hex4(const char *p) { int v = 0; for (int i = 0; i < 4; i++) { if (!isxdigit((uint8_t)p[i])) return -1; v = v * 16 + (isdigit((uint8_t)p[i]) ? p[i] - '0' : (p[i] | 32) - 'a' + 10); } return v; }
static const char *string(const char *p, char **out) {
  if (*p++ != '"') return NULL;
  char *o = *out = malloc(strlen(p) + 1);
  if (!o) return NULL;
  *o = 0;
  while (*p && *p != '"') {
    if ((uint8_t)*p < 0x20) return NULL;
    if (*p != '\\') { *o++ = *p++; *o = 0; continue; }
    p++;
    const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t", *f = *p ? strchr(from, *p) : NULL;
    if (f) { *o++ = to[f - from]; p++; }
    else if (*p == 'u') {
      int c = hex4(p + 1);
      if (c <= 0) return NULL; /* \u0000 is refused too */
      p += 5;
      if (c >= 0xd800 && c < 0xdc00) {
        int d = *p == '\\' && p[1] == 'u' ? hex4(p + 2) : -1;
        if (d < 0xdc00 || d > 0xdfff) return NULL;
        c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); p += 6;
      } else if (c >= 0xdc00 && c < 0xe000) return NULL;
      if (c < 0x80) *o++ = c;
      else if (c < 0x800) { *o++ = 0xc0 | c >> 6; *o++ = 0x80 | (c & 63); }
      else if (c < 0x10000) { *o++ = 0xe0 | c >> 12; *o++ = 0x80 | (c >> 6 & 63); *o++ = 0x80 | (c & 63); }
      else { *o++ = 0xf0 | c >> 18; *o++ = 0x80 | (c >> 12 & 63); *o++ = 0x80 | (c >> 6 & 63); *o++ = 0x80 | (c & 63); }
    } else return NULL;
    *o = 0;
  }
  return *p == '"' ? p + 1 : NULL;
}
static const char *value(const char *p, json **out, int depth) {
  json *j = *out = calloc(1, sizeof *j);
  if (!j || depth > 8) return NULL;
  p = skip(p);
  if (*p == '{' || *p == '[') {
    char end = *p == '{' ? '}' : ']';
    j->type = end == '}' ? J_OBJ : J_ARR;
    json **tail = &j->child;
    p = skip(p + 1);
    if (*p == end) return p + 1;
    for (;;) {
      char *key = NULL;
      if (end == '}') {
        if (!(p = string(skip(p), &key))) { free(key); return NULL; }
        p = skip(p);
        if (*p++ != ':') { free(key); return NULL; }
      }
      p = value(p, tail, depth + 1);
      if (*tail) (*tail)->key = key; else free(key);
      if (!p) return NULL;
      tail = &(*tail)->next;
      p = skip(p);
      if (*p == end) return p + 1;
      if (*p++ != ',') return NULL;
    }
  }
  if (*p == '"') { j->type = J_STR; return string(p, &j->str); }
  if (!strncmp(p, "true", 4)) { j->type = J_BOOL; j->num = 1; return p + 4; }
  if (!strncmp(p, "false", 5)) { j->type = J_BOOL; return p + 5; }
  if (!strncmp(p, "null", 4)) return p + 4;
  if (*p != '-' && !isdigit((uint8_t)*p)) return NULL;
  char *e;
  j->type = J_NUM;
  j->num = strtod(p, &e);
  return isfinite(j->num) ? e : NULL;
}
json *json_parse(const char *t) {
  json *j = NULL;
  const char *e = value(t, &j, 0);
  if (e && !*skip(e)) return j;
  json_free(j);
  return NULL;
}
void json_free(json *j) { while (j) { json *n = j->next; json_free(j->child); free(j->key); free(j->str); free(j); j = n; } }
json *json_get(json *o, const char *k) {
  if (o && o->type == J_OBJ) for (json *c = o->child; c; c = c->next) if (!strcmp(c->key, k)) return c;
  return NULL;
}
void sb(sbuf *b, const char *f, ...) {
  va_list a;
  for (;;) {
    va_start(a, f);
    int n = vsnprintf(b->p + b->n, b->max - b->n, f, a);
    va_end(a);
    if (b->p && b->n + n < b->max) { b->n += n; return; }
    char *p = realloc(b->p, b->max + n + 1024);
    if (!p) return;
    b->p = p; b->max += n + 1024;
  }
}
void sb_str(sbuf *b, const char *s) {
  int ok = valid_utf8(s);
  sb(b, "\"");
  for (; *s; s++) {
    uint8_t c = *s;
    if (c == '"' || c == '\\') sb(b, "\\%c", c);
    else if (c < 0x20 || c == 0x7f) sb(b, "\\u%04x", c);
    else if (c >= 0x80 && !ok) sb(b, "\\ufffd");
    else sb(b, "%c", c);
  }
  sb(b, "\"");
}
