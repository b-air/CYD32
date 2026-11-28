// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Opens the ES8389 playback device directly. No libasound: the UI is a
// static musl binary and cannot load Debian's glibc libasound.
#include "tone.hpp"
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sound/asound.h>

namespace {
int card = -1;
int pcm = -1;
unsigned rate = 48000;
unsigned channels = 2;
char status[96] = "no ALSA card";

bool has_ci(const char *s, size_t n, const char *needle) {
  const size_t m = strlen(needle);
  if (!m || n < m) return false;
  for (size_t i = 0; i + m <= n; i++) {
    size_t j = 0;
    while (j < m && tolower((unsigned char)s[i + j]) == tolower((unsigned char)needle[j])) j++;
    if (j == m) return true;
  }
  return false;
}

void set_status(const char *s) { snprintf(status, sizeof status, "%s", s); }

void mask_set(struct snd_pcm_hw_params *p, int param, unsigned bit) {
  struct snd_mask *m = &p->masks[param - SNDRV_PCM_HW_PARAM_FIRST_MASK];
  memset(m, 0, sizeof *m);
  m->bits[bit >> 5] |= 1u << (bit & 31);
}

void interval_set(struct snd_pcm_hw_params *p, int param, unsigned v) {
  struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
  i->min = i->max = v;
  i->openmin = i->openmax = i->empty = 0;
  i->integer = 1;
}

void params_any(struct snd_pcm_hw_params *p) {
  memset(p, 0, sizeof *p);
  for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++)
    memset(p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK].bits, 0xff, sizeof p->masks[0].bits);
  for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) {
    struct snd_interval *i = &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = 0;
    i->max = ~0u;
  }
  p->rmask = ~0u;
}

bool playback_control(const char *name) {
  if (has_ci(name, strlen(name), "mic") || has_ci(name, strlen(name), "capture") ||
      has_ci(name, strlen(name), "adc"))
    return false;
  return has_ci(name, strlen(name), "speaker") || has_ci(name, strlen(name), "headphone") ||
         has_ci(name, strlen(name), "pcm") || has_ci(name, strlen(name), "dac") ||
         has_ci(name, strlen(name), "playback") || has_ci(name, strlen(name), "output");
}

void raise_mixer(int ctl) {
  struct snd_ctl_elem_list list {};
  if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0 || list.count == 0 || list.count > 256) return;
  struct snd_ctl_elem_id ids[256];
  memset(ids, 0, sizeof ids);
  list.space = list.count;
  list.pids = ids;
  if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) return;
  for (unsigned i = 0; i < list.used && i < list.count; i++) {
    if (!playback_control((const char *)ids[i].name)) continue;
    struct snd_ctl_elem_info info {};
    info.id = ids[i];
    if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) continue;
    if ((info.access & SNDRV_CTL_ELEM_ACCESS_WRITE) == 0) continue;
    if (info.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN && info.type != SNDRV_CTL_ELEM_TYPE_INTEGER) continue;
    struct snd_ctl_elem_value val {};
    val.id = ids[i];
    if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_READ, &val) < 0) continue;
    const unsigned n = info.count > 8 ? 8 : info.count;
    if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) {
      for (unsigned c = 0; c < n; c++) val.value.integer.value[c] = 1;
    } else if (info.value.integer.max > info.value.integer.min) {
      const long level = info.value.integer.min + (info.value.integer.max - info.value.integer.min) * 3 / 4;
      for (unsigned c = 0; c < n; c++) val.value.integer.value[c] = level;
    }
    ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
  }
}

bool configure(int fd, unsigned want_rate, unsigned want_ch) {
  struct snd_pcm_hw_params p;
  params_any(&p);
  mask_set(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
  mask_set(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
  interval_set(&p, SNDRV_PCM_HW_PARAM_CHANNELS, want_ch);
  interval_set(&p, SNDRV_PCM_HW_PARAM_RATE, want_rate);
  interval_set(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, 1024);
  interval_set(&p, SNDRV_PCM_HW_PARAM_PERIODS, 4);
  if (ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &p) < 0) return false;
  p.rmask = ~0u;
  if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) return false;
  rate = p.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
  channels = p.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
  if (!rate || !channels) return false;
  const unsigned period = p.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
  const unsigned buffer = p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
  struct snd_pcm_sw_params sw {};
  sw.period_step = 1;
  sw.avail_min = period ? period : 1024;
  sw.start_threshold = 1;
  sw.stop_threshold = buffer ? buffer : 4096;
  sw.boundary = sw.stop_threshold;
  while (sw.boundary <= (snd_pcm_uframes_t)~0u / 2) sw.boundary *= 2;
  ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw);
  return ioctl(fd, SNDRV_PCM_IOCTL_PREPARE, 0) == 0;
}

bool open_pcm(int which) {
  char path[64];
  snprintf(path, sizeof path, "/dev/snd/pcmC%dD0p", which);
  const int fd = open(path, O_RDWR);
  if (fd < 0) {
    snprintf(status, sizeof status, "card %d %s", which, errno == EACCES ? "permission, group audio" : "no pcm");
    return false;
  }
  const unsigned tries[][2] = {{48000, 2}, {44100, 2}, {48000, 1}};
  for (const auto &t : tries) {
    if (configure(fd, t[0], t[1])) {
      pcm = fd;
      card = which;
      snprintf(status, sizeof status, "es8389 card %d %u Hz", which, rate);
      return true;
    }
  }
  close(fd);
  snprintf(status, sizeof status, "card %d format refused", which);
  return false;
}
}  // namespace

int tone_pick_card(const char *text) {
  int first = -1, es = -1;
  if (!text) return -1;
  const char *p = text;
  while (*p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') {
      const char *eol = strchr(p, '\n');
      if (!eol) break;
      p = eol + 1;
      continue;
    }
    int n = 0;
    while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
    const char *eol = strchr(p, '\n');
    const size_t len = eol ? (size_t)(eol - p) : strlen(p);
    if (first < 0) first = n;
    if (has_ci(p, len, "es8389")) es = n;
    p = eol ? eol + 1 : p + len;
  }
  return es >= 0 ? es : first;
}

const char *tone_status() { return status; }

void tone_init() {
  if (pcm >= 0) return;
  FILE *f = fopen("/proc/asound/cards", "r");
  if (!f) { set_status("no ALSA card"); return; }
  char buf[4096];
  const size_t n = fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  buf[n] = 0;
  const int which = tone_pick_card(buf);
  if (which < 0) { set_status("no ALSA card"); return; }
  char path[64];
  snprintf(path, sizeof path, "/dev/snd/controlC%d", which);
  const int ctl = open(path, O_RDWR);
  if (ctl >= 0) { raise_mixer(ctl); close(ctl); }
  else if (errno == EACCES) snprintf(status, sizeof status, "card %d permission, group audio", which);
  open_pcm(which);
}

void tone_beep() {
  if (pcm < 0) return;
  const unsigned frames = rate / 25;  // 40 ms
  if (frames == 0 || frames > 4096 || channels < 1 || channels > 2) return;
  int16_t buf[4096 * 2];
  for (unsigned i = 0; i < frames; i++) {
    const int16_t s = ((i * 2500 / rate) & 1) ? 16000 : -16000;
    buf[i * channels] = s;
    if (channels == 2) buf[i * channels + 1] = s;
  }
  struct snd_xferi x {};
  x.buf = buf;
  x.frames = frames;
  if (ioctl(pcm, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0 || x.result < 0) {
    ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE, 0);
    ioctl(pcm, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x);
  }
}
