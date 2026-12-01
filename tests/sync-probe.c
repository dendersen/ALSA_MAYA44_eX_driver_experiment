/* SPDX-License-Identifier: GPL-2.0 */
#include <alsa/asoundlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { PERIOD = 1024, CHANNELS = 2, ENGINES = 4 };

/* Deliberately not a divisor of PERIOD: replaying a period changes phase. */
enum { CYCLE = 31 };
static double sine[CYCLE], cosine[CYCLE];

struct continuity {
  double a, b, dc, worst;
  int checked, bad, weak, first_frame, worst_frame;
};

static void check_period(struct continuity *s, const int32_t *buf, int period)
{
  double a = 0, b = 0, dc = 0;
  int start = period * PERIOD;
  /* Fit gain, DC and phase away from either edge, over whole tone cycles. */
  const int count = 24 * CYCLE;
  for (int f = 128; f < 128 + count; f++) {
    int p = (start + f) % CYCLE;
    double v = buf[f * CHANNELS];
    a += v * sine[p];
    b += v * cosine[p];
    dc += v;
  }
  a *= 2.0 / count;
  b *= 2.0 / count;
  dc /= count;
  if (hypot(a, b) < (1 << 20))
    s->weak++;
  double amplitude = hypot(s->a, s->b);
  if (amplitude >= (1 << 20)) {
    int bad = 0;
    s->checked++;
    for (int f = 0; f < PERIOD; f++) {
      int p = (start + f) % CYCLE;
      double expected = s->dc + s->a * sine[p] + s->b * cosine[p];
      double error = fabs(buf[f * CHANNELS] - expected) / amplitude;
      if (error > 0.08 && !bad) {
        if (!s->bad)
          s->first_frame = start + f;
        bad = 1;
      }
      if (error > s->worst) {
        s->worst = error;
        s->worst_frame = start + f;
      }
    }
    s->bad += bad;
  }
  s->a = a;
  s->b = b;
  s->dc = dc;
}

static void check(const char *op, long rc)
{
  if (rc < 0) {
    fprintf(stderr, "%s: %s\n", op, snd_strerror(rc));
    exit(EXIT_FAILURE);
  }
}

static double now(void)
{
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t)) {
    perror("clock_gettime");
    exit(EXIT_FAILURE);
  }
  return t.tv_sec + t.tv_nsec / 1e9;
}

static void transfer(snd_pcm_t *pcm, int playback, int32_t *buf)
{
  long n = playback ? snd_pcm_writei(pcm, buf, PERIOD)
                    : snd_pcm_readi(pcm, buf, PERIOD);
  check(playback ? "write" : "read", n);
  if (n != PERIOD) {
    fprintf(stderr, "short transfer: %ld/%d frames\n", n, PERIOD);
    exit(EXIT_FAILURE);
  }
}

/* mask bits 0/1 = capture pairs, 2/3 = playback pairs. */
int main(int argc, char **argv)
{
  snd_pcm_t *pcm[ENGINES] = {0}, *leader = NULL;
  int32_t buf[PERIOD * CHANNELS] = {0};
  snd_pcm_sw_params_t *sw;
  snd_pcm_hw_params_t *hw;
  int periods = 0, nper = 0;
  /* Capture periods; must not precede the playback queued before START. */
  const int marker[] = {12, 40};
  int peak_frame[2][2] = {{0}};
  long long peak[2][2] = {{0}};
  if (argc != 4)
    return EXIT_FAILURE;
  unsigned int rate = atoi(argv[2]), mask = atoi(argv[3]);
  /*
   * Loopback with one stereo-to-dual-mono cable. Each mode compares two
   * captured paths fed from the same impulse instant:
   *  capture:  Out 1/2 (stereo plug) -> In 1/2 and In 3/4 (mono plugs);
   *            compares capture engine 0 left with capture engine 1 left.
   *  playback: Out 1/2 and Out 3/4 (mono plugs) -> In 1/2 (stereo plug);
   *            compares engine 0 left (from playback engine 2) with
   *            engine 0 right (from playback engine 3).
   */
  const char *mode = getenv("LOOPBACK");
  int loopback = 0;
  int tone_engine = 2;
  struct continuity continuity[2] = {0};
  if (mode && *mode) {
    if (!strcmp(mode, "capture"))
      loopback = 1;
    else if (!strcmp(mode, "playback"))
      loopback = 2;
    else if (!strcmp(mode, "periods") || !strcmp(mode, "periods34")) {
      loopback = 3;
      tone_engine = !strcmp(mode, "periods34") ? 3 : 2;
      for (int i = 0; i < CYCLE; i++) {
        sine[i] = sin(2 * M_PI * i / CYCLE);
        cosine[i] = cos(2 * M_PI * i / CYCLE);
      }
    } else {
      fprintf(stderr, "LOOPBACK must be capture, playback, periods or periods34\n");
      return EXIT_FAILURE;
    }
  }
  if (mask != 15)
    loopback = 0;
  /* Measured path k is (capture engine, channel). */
  const int path_engine[2] = {0, loopback == 1 ? 1 : 0};
  const int path_channel[2] = {0, loopback == 1 ? 0 : 1};
  snd_pcm_hw_params_alloca(&hw);
  snd_pcm_sw_params_alloca(&sw);
  for (int i = 0; i < ENGINES; i++) {
    if (!(mask & (1U << i)))
      continue;
    char dev[128];
    snprintf(dev, sizeof(dev), "hw:%s,%d", argv[1], i % 2);
    check(dev, snd_pcm_open(&pcm[i], dev, i < 2 ? SND_PCM_STREAM_CAPTURE :
                            SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK));
    check("blocking mode", snd_pcm_nonblock(pcm[i], 0));
    check("hw_params_any", snd_pcm_hw_params_any(pcm[i], hw));
    check("access", snd_pcm_hw_params_set_access(pcm[i], hw, SND_PCM_ACCESS_RW_INTERLEAVED));
    check("format", snd_pcm_hw_params_set_format(pcm[i], hw, SND_PCM_FORMAT_S32_LE));
    check("channels", snd_pcm_hw_params_set_channels(pcm[i], hw, CHANNELS));
    check("rate", snd_pcm_hw_params_set_rate(pcm[i], hw, rate, 0));
    check("period", snd_pcm_hw_params_set_period_size(pcm[i], hw, PERIOD, 0));
    /* The driver fixes the buffer at its ring size (ring_periods). */
    check("hw_params", snd_pcm_hw_params(pcm[i], hw));
    snd_pcm_uframes_t frames;
    check("buffer", snd_pcm_hw_params_get_buffer_size(hw, &frames));
    if (nper && nper != (int)(frames / PERIOD)) {
      fprintf(stderr, "engines disagree on buffer size\n");
      return EXIT_FAILURE;
    }
    nper = frames / PERIOD;
    check("sw_params_current", snd_pcm_sw_params_current(pcm[i], sw));
    check("manual start", snd_pcm_sw_params_set_start_threshold(pcm[i], sw, nper * PERIOD + 1));
    check("sw_params", snd_pcm_sw_params(pcm[i], sw));
    if (leader)
      check("link", snd_pcm_link(leader, pcm[i]));
    else
      leader = pcm[i];
  }
  if (!leader || !rate)
    return EXIT_FAILURE;
  if (mask == 15) {
    /* Stop with a period IRQ imminent, then re-prepare the same linked handles. */
    for (int attempt = 0; attempt < 8; attempt++) {
      for (int i = 2; i < ENGINES; i++)
        for (int k = 0; pcm[i] && k < nper; k++)
          transfer(pcm[i], 1, buf);
      check("restart start", snd_pcm_start(leader));
      struct timespec pause = { .tv_nsec = (long)(PERIOD - 8 + 2 * attempt) *
                                            1000000000LL / rate };
      if (nanosleep(&pause, NULL)) {
        perror("nanosleep");
        return EXIT_FAILURE;
      }
      check("restart stop", snd_pcm_drop(leader));
      check("restart prepare", snd_pcm_prepare(leader));
    }
  }
  for (int i = 2; i < ENGINES; i++)
    for (int k = 0; pcm[i] && k < nper; k++)
      transfer(pcm[i], 1, buf);
  double start = now();
  check("start", snd_pcm_start(leader));
  while (periods * PERIOD < (int)rate * 2) {
    for (int i = 0; i < ENGINES; i++) {
      if (!pcm[i])
        continue;
      if (i >= 2) {
        memset(buf, 0, sizeof(buf));
        /* nper periods of silence were queued before START. */
        if (loopback == 3 && i == tone_engine) {
          for (int f = 0; f < PERIOD; f++) {
            int p = ((periods + nper) * PERIOD + f) % CYCLE;
            buf[2 * f] = buf[2 * f + 1] = (int32_t)((1 << 26) * sine[p]);
          }
        } else if ((loopback == 1 || loopback == 2) &&
                   (periods + nper == marker[0] || periods + nper == marker[1])) {
          /* -30 dBFS. Keep right silent where a mono plug grounds it. */
          if (loopback == 2)
            buf[0] = 1 << 26;
          else if (i == 2)
            buf[0] = buf[1] = 1 << 26;
        }
      }
      transfer(pcm[i], i >= 2, buf);
      if (loopback == 3) {
        if (i < 2 && periods >= 5)
          check_period(&continuity[i], buf, periods);
        continue;
      }
      for (int k = 0; loopback && k < 2; k++) {
        if (path_engine[k] != i)
          continue;
        for (int m = 0; m < 2; m++) {
          if (periods < marker[m] - 1 || periods > marker[m] + 2)
            continue;
          for (int f = 0; f < PERIOD; f++) {
            long long level = llabs((long long)buf[f * CHANNELS + path_channel[k]]);
            if (level > peak[k][m]) {
              peak[k][m] = level;
              peak_frame[k][m] = (periods - marker[m]) * PERIOD + f;
            }
          }
        }
      }
    }
    periods++;
  }
  double seconds = now() - start;
  double actual = periods * PERIOD / seconds;
  printf("%d frames in %.4f s (%.0f frames/s requested %u)\n",
         periods * PERIOD, seconds, actual, rate);
  check("stop", snd_pcm_drop(leader));
  for (int i = 0; i < ENGINES; i++)
    if (pcm[i])
      check("close", snd_pcm_close(pcm[i]));
  if (loopback == 3) {
    int failed = 0;
    printf("continuity source: Out %s\n", tone_engine == 3 ? "3/4" : "1/2");
    for (int i = 0; i < 2; i++) {
      struct continuity *s = &continuity[i];
      printf("in%d: anomalous periods %d/%d, weak fits %d, worst %.1f%% at period %d +%d",
             1 + 2 * i, s->bad, s->checked, s->weak, 100 * s->worst,
             s->worst_frame / PERIOD, s->worst_frame % PERIOD);
      if (s->bad)
        printf(", first anomaly at period %d +%d",
               s->first_frame / PERIOD, s->first_frame % PERIOD);
      putchar('\n');
      failed |= !s->checked || s->bad || s->weak;
    }
    if (failed)
      return EXIT_FAILURE;
  } else if (loopback)
    for (int m = 0; m < 2; m++) {
      printf("marker%d %s: peak offsets %d/%d frames, difference %+d; amplitudes %lld/%lld\n",
             m + 1, loopback == 1 ? "capture in1-vs-in3" : "playback out1-vs-out3",
             peak_frame[0][m], peak_frame[1][m],
             peak_frame[1][m] - peak_frame[0][m], peak[0][m], peak[1][m]);
      if (peak[0][m] < (1 << 18) || peak[1][m] < (1 << 18)) {
        fprintf(stderr, "marker too weak; check line routing, levels and wiring\n");
        return EXIT_FAILURE;
      }
    }
  /* Gross rate errors only; this is not a ppm or analog phase measurement. */
  return actual >= rate * 0.95 && actual <= rate * 1.05 ? EXIT_SUCCESS : EXIT_FAILURE;
}
