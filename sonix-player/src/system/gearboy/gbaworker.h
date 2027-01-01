/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SONIX_GBAWORKER_H
#define SONIX_GBAWORKER_H
#include <stdbool.h>
#include <stdint.h>
#include "gba_protocol.h"
typedef struct gba_worker gba_worker;
bool gba_is_rom(const char *path);
gba_worker *gba_worker_start(const char *rom, const char *saves);
bool gba_worker_frame(gba_worker *w, uint16_t keys, bool frameskip, uint16_t *pixels,
                      int16_t *audio, int *frames, bool *new_video);
bool gba_worker_state(gba_worker *w, bool load);
void gba_worker_stop(gba_worker *w);
#endif
