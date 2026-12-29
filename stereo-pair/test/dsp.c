/* Checks the equalizer: measured response against the wanted curve, no overs, no clicks while moving.
 *   gcc -O2 -o /tmp/dsp test/dsp.c -lm -lpthread && /tmp/dsp */
#define main stereod_main
#include "../src/stereod.c"
#undef main
static int bad;
static void expect(const char *what, int ok, double v) { printf("%s %s (%.3f)\n", ok ? "ok  " : "FAIL", what, v); bad |= !ok; }
static double ph;
static double level(double hz, int blocks, double amp, double *peak) { /* dB in the second half */
  double s = 0; int c = 0;
  for (int b = 0; b < blocks; b++) {
    float x[PERIOD];
    for (int i = 0; i < PERIOD; i++) { x[i] = amp * sin(ph); ph += 2 * M_PI * hz / 48000; }
    dsp_run(x, PERIOD);
    for (int i = 0; i < PERIOD; i++) { if (peak && fabs(x[i]) > *peak) *peak = fabs(x[i]); if (b >= blocks / 2) { s += x[i] * x[i]; c++; } }
  }
  return 10 * log10(2 * s / c + 1e-30) - 20 * log10(amp);
}
int main(void) {
  cfg.leader = 0;
  dsp_t d = {.on = 1, .latency_ms = 150};
  dsp_set(&d, 1);
  expect("flat changes nothing", fabs(level(1000, 100, 0.5, NULL)) < 1e-6, level(1000, 20, 0.5, NULL));
  int sets[4][BANDS] = {{50, 40, 20, 0, 0, 0, 0, 0, 0}, {100, 100, 100, 100, 100, 100, 100, 100, 100}, {-100, 100, -100, 100, -100, 100, -100, 100, -100}, {0, 0, 0, 0, 0, 0, 0, 0, 100}};
  for (int s = 0; s < 4; s++) {
    double g[BANDS], worst = 0, peak = 0, top = -99;
    for (int i = 0; i < BANDS; i++) { d.gain[i] = sets[s][i]; g[i] = sets[s][i] / 10.0; }
    dsp_set(&d, 1);
    level(1000, 200, 0.5, NULL);
    biquad_t q[BANDS];
    for (int i = 0; i < BANDS; i++) peaking(&q[i], band_hz[i], g[i]);
    for (double f = 30; f < 20000; f *= 1.31) {
      double v = level(f, 80, 0.99, &peak), e = fabs(v - (response_db(q, f) - headroom_db(g)));
      if (e > worst) worst = e;
      if (v > top) top = v;
    }
    char n[80];
    snprintf(n, sizeof n, "curve %d: error in dB", s); expect(n, worst < 0.1, worst);
    snprintf(n, sizeof n, "curve %d: never louder than the source, dB", s); expect(n, top <= 0.01, top);
  }
  /* a jump between extremes while a tone plays: the steepest sample-to-sample step shows clicks */
  memset(d.gain, 0, sizeof d.gain); dsp_set(&d, 1); level(500, 200, 0.5, NULL);
  double last = 0, step = 0, peak = 0; int first = 1;
  for (int b = 0; b < 400; b++) {
    if (b % 100 == 50) { d.gain[3] = b % 200 == 50 ? 100 : -100; d.balance = b % 200 == 50 ? 0 : 60; dsp_set(&d, 0); }
    float x[PERIOD];
    for (int i = 0; i < PERIOD; i++) { x[i] = 0.5 * sin(ph); ph += 2 * M_PI * 500 / 48000; }
    dsp_run(x, PERIOD);
    for (int i = 0; i < PERIOD; i++) { if (!first && fabs(x[i] - last) > step) step = fabs(x[i] - last); if (fabs(x[i]) > peak) peak = fabs(x[i]); last = x[i]; first = 0; }
  }
  expect("no clicks while moving", step < 0.5 * 2 * M_PI * 500 / 48000 * 1.25, step); expect("no overshoot while moving", peak < 0.6, peak);
  d = (dsp_t){.on = 1, .latency_ms = 150, .balance = 100};
  dsp_set(&d, 1); expect("full right: this left speaker is silent", level(1000, 200, .5, NULL) < -80, level(1000, 20, .5, NULL));
  dsp_set(&d, 0); expect("full right: the right one is not", fabs(level(1000, 200, .5, NULL)) < .01, level(1000, 20, .5, NULL));
  return bad;
}
