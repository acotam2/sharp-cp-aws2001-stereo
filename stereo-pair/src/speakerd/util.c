#include "speakerd.h"
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

char dir_prog[256], dir_run[256], dir_conf[256];

int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
void logmsg(const char *f, ...) { /* never log network names or keys: the log is part of the report people share */
  char b[400];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof b, f, a);
  va_end(a);
  fprintf(stderr, "[speakerd %.1f] %s\n", now_ms() / 1000.0, b);
}
void random_bytes(void *p, size_t n) {
  int f = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (f < 0 || read(f, p, n) != (ssize_t)n) { logmsg("no random numbers"); exit(1); }
  close(f);
}
int read_file(const char *path, char *buf, size_t size) {
  int f = open(path, O_RDONLY | O_CLOEXEC), n = 0, r;
  buf[0] = 0;
  if (f < 0) return -1;
  while (n < (int)size - 1 && (r = read(f, buf + n, size - 1 - n)) > 0) n += r;
  close(f);
  buf[n] = 0;
  return n;
}
static int put(const char *path, const char *buf, size_t n, int sync) {
  int f = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), ok;
  if (f < 0) return -1;
  ok = write(f, buf, n) == (ssize_t)n && (!sync || fsync(f) == 0);
  if (close(f)) ok = 0;
  return ok ? 0 : -1;
}
int write_file(const char *path, const char *buf, size_t n) { return put(path, buf, n, 0); }
static void sync_dir(const char *path) {
  char d[300];
  snprintf(d, sizeof d, "%s", path);
  int f = open(dirname(d), O_RDONLY | O_CLOEXEC);
  if (f >= 0) { fsync(f); close(f); }
}
int save_file(const char *path, const char *buf, size_t n) {
  char tmp[300];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  if (put(tmp, buf, n, 1) || rename(tmp, path)) { logmsg("cannot save %s: %s", path, strerror(errno)); return -1; }
  sync_dir(path);
  return 0;
}
void to_hex(char *out, const void *in, size_t n) {
  const uint8_t *p = in;
  for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]);
  out[2 * n] = 0;
}
int from_hex(void *out, const char *in, size_t max) {
  uint8_t *o = out;
  size_t n = strlen(in);
  if (n % 2 || n / 2 > max || strspn(in, "0123456789abcdefABCDEF") != n) return -1;
  for (size_t i = 0; i < n / 2; i++) { unsigned v; sscanf(in + 2 * i, "%2x", &v); o[i] = v; }
  return n / 2;
}
int valid_utf8(const char *str) {
  const uint8_t *s = (const uint8_t *)str;
  while (*s) {
    int n = *s < 0x80 ? 0 : *s >= 0xc2 && *s < 0xe0 ? 1 : (*s & 0xf0) == 0xe0 ? 2 : *s >= 0xf0 && *s < 0xf5 ? 3 : -1;
    if (n < 0) return 0;
    if ((*s == 0xe0 && s[1] < 0xa0) || (*s == 0xed && s[1] >= 0xa0) || (*s == 0xf0 && s[1] < 0x90) || (*s == 0xf4 && s[1] >= 0x90)) return 0;
    for (s++; n; n--, s++) if ((*s & 0xc0) != 0x80) return 0;
  }
  return 1;
}
int env_int(const char *name, int otherwise) { const char *v = getenv(name); return v && *v ? atoi(v) : otherwise; }

pid_t spawn(char *const argv[], char *const env[], int *out_fd, const char *log, int own_group) {
  int p[2] = {-1, -1};
  if (out_fd && pipe2(p, O_CLOEXEC) < 0) return -1;
  pid_t pid = fork();
  if (pid) {
    if (out_fd) { close(p[1]); if (pid < 0) close(p[0]); else *out_fd = p[0]; }
    return pid;
  }
  if (own_group) setpgid(0, 0);
  else prctl(PR_SET_PDEATHSIG, SIGTERM); /* the sound programs must not outlive this one */
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, NULL);
  signal(SIGPIPE, SIG_DFL);
  int nul = open("/dev/null", O_RDWR);
  dup2(nul, 0);
  int l = -1;
  if (log) {
    char path[300];
    snprintf(path, sizeof path, "%s/%s", dir_run, log);
    l = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
  }
  if (l < 0) l = nul;
  dup2(out_fd ? p[1] : l, 1);
  dup2(l, 2);
  for (; env && *env; env++) putenv(*env);
  if (chdir(dir_prog)) _exit(126);
  execvp(argv[0], argv);
  _exit(127);
}

/* The speaker gathers almost no randomness of its own, and hostapd turns the first devices away
 * until /dev/random has some. So collect it from the timing of memory accesses, as haveged and
 * jitterentropy do: 64 timings for every bit that is credited. */
void more_entropy(void) {
  static uint8_t mem[65536];
  static uint32_t at;
  char b[16] = "";
  if (read_file("/proc/sys/kernel/random/entropy_avail", b, sizeof b) <= 0 || atoi(b) >= 256) return;
  int f = open("/dev/random", O_WRONLY | O_CLOEXEC);
  if (f < 0) return;
  for (int k = 0; k < 8; k++) {
    struct { int entropy_count, buf_size; uint8_t buf[20]; } e = {.entropy_count = 128, .buf_size = 20}; /* rand_pool_info */
    static struct { uint8_t last[20]; uint32_t t[8192]; } in;
    int same = 0;
    for (int i = 0; i < 8192; i++) {
      struct timespec a, z;
      clock_gettime(CLOCK_MONOTONIC_RAW, &a);
      for (int j = 0; j < 8; j++) { at = at * 1103515245u + 12345u + mem[at >> 16]; mem[at >> 16]++; }
      clock_gettime(CLOCK_MONOTONIC_RAW, &z);
      in.t[i] = z.tv_nsec - a.tv_nsec;
      if (i && in.t[i] == in.t[i - 1]) same++;
    }
    if (same > 7800) break; /* this clock is too coarse to tell anything */
    sha1(&in, sizeof in, e.buf);
    memcpy(in.last, e.buf, 20);
    if (ioctl(f, _IOW('R', 0x03, int[2]), &e) < 0) break; /* RNDADDENTROPY */
  }
  close(f);
}

int pack(const char *dir) {
  DIR *d = opendir(dir);
  struct dirent *e;
  if (!d) return 1;
  while ((e = readdir(d))) {
    char p[400], h[512] = "", b[4096];
    struct stat st;
    if (e->d_name[0] == '.' || snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= 100 || stat(p, &st)) continue;
    if (S_ISDIR(st.st_mode)) { pack(p); continue; }
    FILE *f = fopen(p, "re");
    if (!f) continue;
    long size = st.st_size, left = size;
    unsigned sum = 0;
    strcpy(h, p);
    sprintf(h + 100, "0000644"); sprintf(h + 108, "0000000"); sprintf(h + 116, "0000000");
    sprintf(h + 124, "%011lo", (unsigned long)size); sprintf(h + 136, "%011o", 0);
    memset(h + 148, ' ', 8); h[156] = '0'; memcpy(h + 257, "ustar\00000", 8);
    for (int i = 0; i < 512; i++) sum += (uint8_t)h[i];
    sprintf(h + 148, "%06o", sum);
    fwrite(h, 1, 512, stdout);
    while (left > 0) { /* exactly the promised size, even if the file changes meanwhile */
      size_t want = left < (long)sizeof b ? left : (long)sizeof b, got = fread(b, 1, want, f);
      memset(b + got, 0, want - got);
      fwrite(b, 1, want, stdout);
      left -= want;
    }
    memset(b, 0, 512);
    if (size % 512) fwrite(b, 1, 512 - size % 512, stdout);
    fclose(f);
  }
  closedir(d);
  if (!strchr(dir, '/')) { char z[1024] = ""; fwrite(z, 1, 1024, stdout); }
  return fflush(stdout) ? 1 : 0;
}

int rerun(const char *file) {
  char b[1024], *a[40];
  int n = read_file(file, b, sizeof b), k = 0;
  for (int i = 0; i < n && k < 39; i += strlen(b + i) + 1) a[k++] = b + i;
  a[k] = NULL;
  if (k) execvp(a[0], a);
  return 1;
}
