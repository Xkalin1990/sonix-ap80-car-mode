// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the production (non HOST_BUILD) GBA launch gate and actual helper
// using the AP80's card-relative procfs symlink and measured physical memory.
#define _GNU_SOURCE
#include "src/system/gearboy/gbaworker.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *meminfo;
static bool receiving;
bool localsend_running(void) { return receiving; }
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if(!strcmp(path,"/proc/meminfo"))return fmemopen((void *)meminfo,strlen(meminfo),"r");
    return __real_fopen(path,mode);
}
ssize_t __real_readlink(const char *, char *, size_t);
ssize_t __wrap_readlink(const char *path,char *buf,size_t n) {
    // VFAT on the AP80 reports this inaccessible card-relative name.
    if(!strcmp(path,"/proc/self/exe")){
        const char fake[]="/sonix/sonix_player";
        size_t len=sizeof(fake)-1;if(len>n)len=n;
        memcpy(buf,fake,len);return (ssize_t)len;
    }
    return __real_readlink(path,buf,n);
}
static void playable(const char *rom,const char *saves) {
    gba_worker *w=gba_worker_start(rom,saves);
    assert(w);
    uint16_t pixels[GBA_WIDTH*GBA_HEIGHT];
    int16_t audio[GBA_AUDIO_MAX_FRAMES*2];
    int frames=0;bool video=false;
    for(int i=0;i<6;++i) assert(gba_worker_frame(w,0,false,pixels,audio,&frames,&video));
    assert(video&&frames>0);
    gba_worker_stop(w);
}
int main(int argc,char **argv) {
    assert(argc==3);
    // Real physical logs: all three launches failed at 16072..16160 KiB.
    meminfo="MemTotal: 65536 kB\nMemFree: 5000 kB\nMemAvailable: 16072 kB\n";
    playable(argv[1],argv[2]);
    meminfo="MemTotal: 65536 kB\nMemFree: 20000 kB\nMemAvailable: 14335 kB\n";
    assert(!gba_worker_start(argv[1],argv[2])); // authoritative modern value
    meminfo="MemTotal: 65536 kB\nMemFree: 15000 kB\n"; // legacy kernel
    playable(argv[1],argv[2]);
    meminfo="MemTotal: 65536 kB\nMemFree: 14000 kB\n";
    assert(!gba_worker_start(argv[1],argv[2]));
    meminfo="MemAvailable: 20000 kB\n";
    receiving=true;assert(!gba_worker_start(argv[1],argv[2]));
    puts("AP80 card-relative procfs, measured memory, legacy fallback and low-memory/LocalSend gates PASS");
    return 0;
}
