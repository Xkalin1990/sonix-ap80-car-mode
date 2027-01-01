/* SPDX-License-Identifier: MIT */
/* A small process protocol, shared by the independent GBA worker and Sonix.
 * A SOCK_SEQPACKET request/reply orders accesses to the shared frame buffer.
 * No pointers or native ABI-dependent fields cross the interface. */
#ifndef SONIX_GBA_PROTOCOL_H
#define SONIX_GBA_PROTOCOL_H
#include <stdint.h>
#define GBA_PROTOCOL_VERSION 1u
#define GBA_WIDTH 240
#define GBA_HEIGHT 160
#define GBA_AUDIO_RATE 32768
#define GBA_AUDIO_MAX_FRAMES 1100
#define GBA_KEY_L 0x0100
#define GBA_KEY_R 0x0200
enum { GBA_CMD_FRAME = 1, GBA_CMD_SAVE, GBA_CMD_LOAD, GBA_CMD_QUIT };
typedef struct {
    uint32_t version, op, keys, frameskip;
} gba_command;
typedef struct {
    uint32_t version, ok;
} gba_reply;
typedef struct {
    uint32_t audio_frames;
    uint32_t video_valid;
    uint16_t video[GBA_WIDTH * GBA_HEIGHT];
    int16_t audio[GBA_AUDIO_MAX_FRAMES * 2];
} gba_buffer;
#endif
