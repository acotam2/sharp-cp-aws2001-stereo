/* savetree FOLDER: writes everything in FOLDER to its output as a tar archive, because the speaker's
 * BusyBox can only unpack them. Keeps names, owners, permissions, times, links and named pipes.
 * Stays on one file system. Ends with 1 if anything could not be read. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
static dev_t dev;
static void fail(const char *p) { perror(p); bad = 1; }
static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

static int header(const char *name, const struct stat *st, char type, long size, const char *link) {
  char h[512] = "";
  size_t n = strlen(name);
  const char *cut = name;
  if (n > 100) { /* the part up to a slash goes into the prefix field */
    for (cut = name + n - 101; *cut && *cut != '/'; cut++) {}
    if (!*cut || !cut[1] || cut - name > 155) { fprintf(stderr, "%s: name too long\n", name); bad = 1; return 0; }
    memcpy(h + 345, name, cut - name);
    cut++;
  }
  memcpy(h, cut, strlen(cut));
  sprintf(h + 100, "%07o", (unsigned)st->st_mode & 07777);
  sprintf(h + 108, "%07o", (unsigned)st->st_uid);
  sprintf(h + 116, "%07o", (unsigned)st->st_gid);
  sprintf(h + 124, "%011lo", (unsigned long)size);
  sprintf(h + 136, "%011lo", (unsigned long)st->st_mtime);
  memset(h + 148, ' ', 8);
  h[156] = type;
  memcpy(h + 157, link, strlen(link));
  memcpy(h + 257, "ustar\00000", 8);
  unsigned sum = 0;
  for (int i = 0; i < 512; i++) sum += (unsigned char)h[i];
  sprintf(h + 148, "%06o", sum);
  if (fwrite(h, 512, 1, stdout) != 1) fail("output");
  return 1;
}
static void walk(const char *dir) { /* "." is the start */
  struct dirent **e;
  int n = scandir(dir, &e, NULL, by_name);
  if (n < 0) { fail(dir); return; }
  for (int i = 0; i < n; free(e[i++])) {
    char p[4096], link[102] = "";
    static char b[65536];
    struct stat st;
    if (!strcmp(e[i]->d_name, ".") || !strcmp(e[i]->d_name, "..")) continue;
    if (snprintf(p, sizeof p - 1, "%s/%s", dir, e[i]->d_name) >= (int)sizeof p - 1) { fail(dir); continue; }
    if (lstat(p, &st)) { fail(p); continue; }
    if (S_ISDIR(st.st_mode)) {
      strcat(p, "/"); header(p, &st, '5', 0, ""); p[strlen(p) - 1] = 0;
      if (st.st_dev == dev) walk(p);
    } else if (S_ISLNK(st.st_mode)) {
      ssize_t l = readlink(p, link, sizeof link - 1);
      if (l < 0 || l > 100) { fail(p); continue; }
      link[l] = 0;
      header(p, &st, '2', 0, link);
    } else if (S_ISFIFO(st.st_mode)) header(p, &st, '6', 0, "");
    else if (S_ISREG(st.st_mode)) {
      int f = open(p, O_RDONLY);
      if (f < 0) { fail(p); continue; }
      long left = st.st_size;
      if (!header(p, &st, '0', left, "")) { close(f); continue; }
      while (left > 0) {
        ssize_t got = read(f, b, left < (long)sizeof b ? left : (long)sizeof b);
        if (got <= 0) { fail(p); break; }
        fwrite(b, 1, got, stdout);
        left -= got;
      }
      close(f);
      memset(b, 0, 512);
      if (st.st_size % 512) fwrite(b, 1, 512 - st.st_size % 512, stdout);
    } else fprintf(stderr, "%s: left out, not a file\n", p); /* sockets and devices */
  }
  free(e);
}
int main(int argc, char **argv) {
  struct stat st;
  static char end[1024];
  if (argc != 2 || chdir(argv[1]) || stat(".", &st)) { perror("savetree"); return 2; }
  dev = st.st_dev;
  walk(".");
  fwrite(end, 1, sizeof end, stdout);
  if (fflush(stdout) || ferror(stdout)) fail("output");
  return bad;
}
