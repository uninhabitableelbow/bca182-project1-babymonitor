/* task_audio.h - what the console and app_init() need from the audio pipeline. */
#ifndef TASK_AUDIO_H
#define TASK_AUDIO_H

#include <stdint.h>

#include "FreeRTOS.h"
#include "stream_buffer.h"

#ifndef ENABLE_MICDUMP
#define ENABLE_MICDUMP 0
#endif
#define MICDUMP_BAUD 460800u

void audio_init_queues(void);
void cry_set_verbose(int on);
uint32_t cry_state_bytes(void);
uint32_t audio_pool_blocks(void);
#if ENABLE_MICDUMP
void audio_micdump(int seconds);
#endif

#endif
