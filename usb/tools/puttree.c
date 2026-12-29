/* Makes the folder TO equal to the folder FROM, for putting a backup back.
 *   puttree check FROM TO   lists what differs; ends with 0 if nothing does, 3 if something does
 *   puttree fill FROM TO    adds what is missing in TO and replaces what differs
 *   puttree prune FROM TO   removes from TO what FROM doesn't have
 * A file is written beside the old one and then takes its place in one step, so that after a power
 * cut there is either the old or the new one. What is already right isn't touched. Stays on one file
 * system and never follows links. Sockets and devices are left alone, and so are the three files in
 * which the stock software keeps its current state. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define TEMP ".new-stereo"

static int bad, differs;
static enum { CHECK, FILL, PRUNE } mode;
static dev_t dev;
static void fail(const char *p) { fprintf(stderr, "%s: %s\n", p, strerror(errno)); bad = 1; }
#ifdef TESTCUT /* the tests cut the power before the Nth change */
#include <signal.h>
static void change(void) {
  int at = 0, n = 0; /* counted in files, because puttree runs several times */
  FILE *f = fopen("/host/cutop", "r");
  if (!f) return;
  if (fscanf(f, "%d", &at) != 1) at = 0;
  fclose(f);
  if ((f = fopen("/host/ops", "r"))) { if (fscanf(f, "%d", &n) != 1) n = 0; fclose(f); }
  if ((f = fopen("/host/ops", "w"))) { fprintf(f, "%d", ++n); fclose(f); }
  if (at && n == at) { unlink("/host/cutop"); kill(-1, SIGKILL); raise(SIGKILL); }
}
#else
static void change(void) {}
#endif
static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }
static int join(char out[4096], const char *a, const char *b) {
  if (snprintf(out, 4096, "%s/%s", a, b) < 4096) return 1;
  errno = ENAMETOOLONG; fail(a); return 0;
}
static int is_state(const char *n) { return !strcmp(n, "a2dp_state") || !strcmp(n, "amp_state") || !strcmp(n, "p2p_state"); }
static int kept(const struct stat *s) { return !S_ISREG(s->st_mode) && !S_ISDIR(s->st_mode) && !S_ISLNK(s->st_mode) && !S_ISFIFO(s->st_mode); }
static void sync_dir(const char *d) {
  int f = open(d, O_RDONLY | O_DIRECTORY);
  if (f < 0 || fsync(f)) fail(d);
  if (f >= 0) close(f);
}
static int same_owner(const struct stat *a, const struct stat *b) {
  return a->st_uid == b->st_uid && a->st_gid == b->st_gid && (S_ISLNK(a->st_mode) || (a->st_mode & 07777) == (b->st_mode & 07777));
}
static int same_content(const char *a, const char *b) {
  static char x[65536], y[65536];
  FILE *f = fopen(a, "r"), *g = fopen(b, "r");
  int same = f && g;
  while (same) {
    size_t n = fread(x, 1, sizeof x, f), m = fread(y, 1, sizeof y, g);
    if (n != m || memcmp(x, y, n) || ferror(f) || ferror(g)) same = 0;
    else if (n < sizeof x) break;
  }
  if (f) fclose(f);
  if (g) fclose(g);
  return same;
}
static int same_link(const char *a, const char *b) {
  char x[4096], y[4096];
  ssize_t n = readlink(a, x, sizeof x), m = readlink(b, y, sizeof y);
  return n > 0 && n == m && !memcmp(x, y, n);
}
static int owner(const char *p, const struct stat *s) { /* chown first: it can clear permission bits */
  return lchown(p, s->st_uid, s->st_gid) || (!S_ISLNK(s->st_mode) && chmod(p, s->st_mode & 07777));
}
static void drop(const char *p, const struct stat *s) {
  if (S_ISDIR(s->st_mode)) {
    struct dirent **e;
    int n = s->st_dev == dev ? scandir(p, &e, NULL, by_name) : -1;
    if (n < 0) { fail(p); return; }
    for (int i = 0; i < n; free(e[i++])) {
      char q[4096];
      struct stat t;
      if (!strcmp(e[i]->d_name, ".") || !strcmp(e[i]->d_name, "..") || !join(q, p, e[i]->d_name)) continue;
      if (lstat(q, &t)) fail(q); else drop(q, &t);
    }
    free(e);
    change();
    if (rmdir(p)) fail(p);
  } else { change(); if (unlink(p)) fail(p); }
}
static int copy(const char *a, const char *t, const struct stat *s) {
  static char b[65536];
  int in = open(a, O_RDONLY), out = open(t, O_WRONLY | O_CREAT | O_EXCL, 0600), ok = in >= 0 && out >= 0;
  ssize_t n = 0;
  while (ok && (n = read(in, b, sizeof b)) > 0) if (write(out, b, n) != n) ok = 0;
  if (n < 0) ok = 0;
  struct timespec w[2] = {s->st_atim, s->st_mtim};
  if (ok && (fchown(out, s->st_uid, s->st_gid) || fchmod(out, s->st_mode & 07777) || futimens(out, w) || fsync(out))) ok = 0;
  if (in >= 0) close(in);
  if (out >= 0 && close(out)) ok = 0;
  return ok;
}
static void note(const char *what, const char *p) { differs = 1; printf("%s %s\n", what, p); }

static void walk(const char *from, const char *to) {
  struct dirent **e;
  int n = scandir(mode == PRUNE ? to : from, &e, NULL, by_name), changed = 0;
  if (n < 0) { fail(from); return; }
  for (int i = 0; i < n; free(e[i++])) {
    const char *name = e[i]->d_name;
    char a[4096], b[4096], t[4096];
    struct stat s, d;
    if (!strcmp(name, ".") || !strcmp(name, "..") || is_state(name)) continue;
    if (!join(a, from, name) || !join(b, to, name) || !join(t, to, TEMP)) continue;
    int have = !lstat(b, &d);
    if (!have && errno != ENOENT) { fail(b); continue; }
    if (lstat(a, &s)) {
      if (errno != ENOENT) fail(a);
      else if (mode == PRUNE && have && !kept(&d)) { note("removed", b); drop(b, &d); changed = 1; }
      continue;
    }
    if (mode == PRUNE) { if (S_ISDIR(s.st_mode) && have && S_ISDIR(d.st_mode) && d.st_dev == dev) walk(a, b); continue; }
    int same = have && (s.st_mode & S_IFMT) == (d.st_mode & S_IFMT);
    if (same && S_ISREG(s.st_mode)) same = s.st_size == d.st_size && same_content(a, b);
    if (same && S_ISLNK(s.st_mode)) same = same_link(a, b);
    if (mode == CHECK) {
      if (!same || !same_owner(&s, &d)) note(have ? "differs" : "missing", b);
      if (same && S_ISDIR(s.st_mode) && d.st_dev == dev) walk(a, b);
      continue;
    }
    if (!same) {
      note(have ? "replaced" : "added", b);
      struct stat o;
      if (!lstat(t, &o)) drop(t, &o); /* left by a power cut */
      if (have && (S_ISDIR(s.st_mode) || S_ISDIR(d.st_mode))) drop(b, &d); /* a folder can't be swapped in one step */
      change();
      char l[4096] = "";
      int ok = S_ISREG(s.st_mode) ? copy(a, t, &s)
             : S_ISDIR(s.st_mode) ? !mkdir(t, 0700) && !owner(t, &s)
             : S_ISFIFO(s.st_mode) ? !mkfifo(t, 0600) && !owner(t, &s)
             : S_ISLNK(s.st_mode) ? readlink(a, l, sizeof l - 1) > 0 && !symlink(l, t) && !owner(t, &s) : 0;
      if (!ok) { fail(b); unlink(t); continue; }
      change();
      if (rename(t, b)) { fail(b); unlink(t); continue; }
      changed = 1;
    } else if (!same_owner(&s, &d)) { note("permissions", b); change(); if (owner(b, &s)) fail(b); changed = 1; }
    if (S_ISDIR(s.st_mode) && (!same || d.st_dev == dev)) walk(a, b);
  }
  free(e);
  if (changed) sync_dir(to);
}
static void extras(const char *from, const char *to) { /* for check: what PRUNE would remove */
  struct dirent **e;
  int n = scandir(to, &e, NULL, by_name);
  if (n < 0) { fail(to); return; }
  for (int i = 0; i < n; free(e[i++])) {
    char a[4096], b[4096];
    struct stat s, d;
    const char *name = e[i]->d_name;
    if (!strcmp(name, ".") || !strcmp(name, "..") || is_state(name) || !join(a, from, name) || !join(b, to, name)) continue;
    if (lstat(b, &d)) { fail(b); continue; }
    if (lstat(a, &s)) { if (!kept(&d)) note("extra", b); }
    else if (S_ISDIR(s.st_mode) && S_ISDIR(d.st_mode) && d.st_dev == dev) extras(a, b);
  }
  free(e);
}
int main(int argc, char **argv) {
  struct stat s, d;
  if (argc != 4 || (strcmp(argv[1], "check") && strcmp(argv[1], "fill") && strcmp(argv[1], "prune"))) return 2;
  mode = *argv[1] == 'c' ? CHECK : *argv[1] == 'f' ? FILL : PRUNE;
  if (stat(argv[2], &s) || stat(argv[3], &d) || !S_ISDIR(s.st_mode) || !S_ISDIR(d.st_mode)) { fail("puttree"); return 2; }
  dev = d.st_dev;
  umask(0);
  walk(argv[2], argv[3]);
  if (mode == CHECK) extras(argv[2], argv[3]);
  if (fflush(stdout)) bad = 1;
  return bad ? 1 : mode == CHECK && differs ? 3 : 0;
}
