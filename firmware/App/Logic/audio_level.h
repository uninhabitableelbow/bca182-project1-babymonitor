/*
 * audio_level.h - turns the codec's stereo blocks into the mono signal and meters it. Keeps no audio.
 * The on-board microphone M1 is wired across LIN1/RIN1, so the right channel is an inverted copy of the left
 * (measured on this board: correlation -0.96 in room noise). Mono = (L - R) / 2.
 * The classifier gets that raw mono signal. Only the meter uses a 220 Hz high-pass, because the room noise on
 * this board is mostly mains hum at 100-150 Hz.
 */
#ifndef AUDIO_LEVEL_H
#define AUDIO_LEVEL_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  float x1, x2, y1, y2;   /* high-pass state */
  float rms_dbfs;         /* last block after the high-pass; 0 dBFS = full-scale square wave */
  float raw_dbfs;         /* last block before the high-pass, DC removed */
  float avg_dbfs;         /* rms_dbfs smoothed over about 0.5 s */
  float floor_dbfs;       /* noise floor: follows quiet quickly, noise slowly */
  float lr_corr;          /* correlation of L and R, smoothed over about 0.5 s; near -1 with the microphone */
  uint32_t clipped;       /* samples at the limits since the start */
  uint32_t flat_blocks;   /* blocks in a row where the signal did not move at all: stuck data */
  uint32_t odd_blocks;    /* blocks in a row where L and R were not inverted copies: no microphone signal */
  uint8_t started;
} audio_level_t;

void audio_level_init(audio_level_t *l);
/* n stereo frames (L, R, L, R ...) -> n mono samples in out, and updates the meter. */
void audio_level_block(audio_level_t *l, const int16_t *stereo, int16_t *out, size_t n);

/* Maps the user's threshold onto the classifier's own one: thr -> model_thr, 0 -> 0, 1 -> 1, monotone. */
float cry_apply_threshold(float p, float thr, float model_thr);

#endif
