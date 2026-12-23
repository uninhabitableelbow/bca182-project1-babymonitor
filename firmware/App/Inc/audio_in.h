/*
 * audio_in.h - on-board microphone M1 -> ES8388 ADC -> I2S3ext -> circular DMA (register level).
 *   I2S3 is the master and sends zeros (it makes MCLK, BCLK and LRCK); I2S3ext receives.
 *   PC7 MCK, PA15 WS, PB3 CK, PB5 SD (AF6), PB4 ext_SD (AF7)
 *   TX: DMA1 Stream7 Ch0 (one zero, circular); RX: DMA1 Stream2 Ch2 (double half-buffer, interrupt)
 *   fs = PLLI2S 86 MHz / 256 / 21 = 15997 Hz, 16-bit stereo.
 * Verified on this board with tools/mictest. The audio stays in RAM and is overwritten every 64 ms.
 */
#ifndef AUDIO_IN_H
#define AUDIO_IN_H

#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#define AUDIO_FS     15997u
#define AUDIO_BLOCK  512u     /* frames per half buffer: 32 ms */

/* Starts (or restarts) clocks and DMA; `notify` gets one notification per finished block. */
void audio_in_start(TaskHandle_t notify);
/* The newest finished block (stereo) and the time of its interrupt. */
const int16_t *audio_in_block(uint32_t *t_us);
uint32_t audio_in_dma_errors(void);   /* DMA transfer errors + I2S overruns; an increase needs a restart */

/* ES8388 over the shared soft I2C2 bus. MCLK must be running. 1 = every register was acknowledged. */
int es8388_init(void);
int es8388_set_gain(int db);          /* 0..24 in 3 dB steps */
int es8388_get_gain(void);

#endif
