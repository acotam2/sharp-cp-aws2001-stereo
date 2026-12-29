/* The PAIR button. While speakerd runs it takes the button over; if speakerd stops, the kernel
 * gives it back to the stock software at once. The stock software must not see long presses: it
 * answers them by rewriting its Wi-Fi files in flash and starting its TV pairing, which takes the
 * radio away from us. */
#include "speakerd.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int fd = -1, held;
static int64_t down_at, look_at;

int button_fd(void) { return fd; }
void button_init(void) {
  char p[40], name[64];
  const char *fake = getenv("BUTTON_DEVICE");
  if (fake) { fd = open(fake, O_RDWR | O_NONBLOCK | O_CLOEXEC); return; }
  for (int i = 0; i < 8 && fd < 0; i++) {
    snprintf(p, sizeof p, "/dev/input/event%d", i);
    if ((fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0) continue;
    if (ioctl(fd, EVIOCGNAME(sizeof name), name) < 0 || strcmp(name, "gpio_keypad")) { close(fd); fd = -1; }
  }
  if (fd < 0) { logmsg("no button found"); look_at = now_ms() + 30000; return; }
  logmsg(ioctl(fd, EVIOCGRAB, 1) == 0 ? "button ready" : "button: the stock software also reacts to it");
}
static void act(const char *kind) {
  logmsg("button: %s", kind);
  if (role != ROLE_LEADER && !strcmp(kind, "pairing")) do_pairing(); /* does something only without the first speaker */
  if (role == ROLE_LEADER) leader_event(kind);
  else if (leader_reachable) peer_event(kind);
  else if (!strcmp(kind, "reset")) leader_event(kind);
  else net_replan(0); /* can't ask the first speaker: look for it again */
}
void button_readable(void) {
  struct input_event e;
  ssize_t n;
  while ((n = read(fd, &e, sizeof e)) == sizeof e) {
    if (e.type != EV_KEY || e.value == 2) continue;
    int64_t t = now_ms();
    if (e.value && !held) { held = 1; down_at = t; }
    else if (!e.value && held == 1) {
      held = 0;
      if (t - down_at >= 2000) act("pairing");
      else if (t - down_at >= 30) act("mode");
    } else if (!e.value) held = 0;
  }
  if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(fd); fd = -1; held = 0; look_at = now_ms() + 5000; }
}
void button_poll(void) {
  int64_t t = now_ms();
  if (fd < 0) { if (look_at && t > look_at) { look_at = 0; button_init(); } return; }
  if (held == 1) {
    if (t - down_at >= 10000) { held = 2; act("reset"); }
    else if (t - down_at >= 2000) led_show(t - down_at >= 7000 ? "reset" : "pairing", 300);
  }
}
