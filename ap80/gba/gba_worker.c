/* SPDX-License-Identifier: GPL-2.0-or-later
 * Standalone libretro frontend for gpSP. Does not link any Sonix code. */
#define _POSIX_C_SOURCE 200809L
#include "libretro.h"
#include "../../sonix-player/src/system/gearboy/gba_protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdarg.h>

#define SAVE_MAX (4u * 1024u * 1024u)
static gba_buffer *buf;
static uint32_t keys, frameskip;
static bool option_changed;
static const char *bios_dir;
static void log_core(enum retro_log_level level, const char *fmt, ...) {
    if (level < RETRO_LOG_WARN) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}
static bool env(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_core; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *(const char **)data = bios_dir; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        if (!strcmp(v->key, "gpsp_bios")) v->value = "auto";
        else if (!strcmp(v->key, "gpsp_drc")) v->value = "enabled";
        else if (!strcmp(v->key, "gpsp_sound_rate")) v->value = "32768";
        else if (!strcmp(v->key, "gpsp_frameskip")) v->value = frameskip ? "fixed_interval" : "disabled";
        else if (!strcmp(v->key, "gpsp_frameskip_interval")) v->value = "1";
        else if (!strcmp(v->key, "gpsp_frame_mixing")) v->value = "disabled";
        else if (!strcmp(v->key, "gpsp_rtc_time_source")) v->value = "system";
        else { v->value = NULL; return false; }
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = option_changed; option_changed = false; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        return ((struct retro_system_av_info *)data)->timing.sample_rate == GBA_AUDIO_RATE;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
        return true;
    default: return false;
    }
}
static void video(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!data || w != GBA_WIDTH || h != GBA_HEIGHT || pitch < GBA_WIDTH * 2u) return;
    for (unsigned y=0; y<h; ++y)
        memcpy(buf->video + y*GBA_WIDTH, (const uint8_t *)data + y*pitch, GBA_WIDTH*2u);
    buf->video_valid = 1;
}
static size_t audio_batch(const int16_t *data, size_t frames) {
    if (frames > GBA_AUDIO_MAX_FRAMES - buf->audio_frames)
        frames = GBA_AUDIO_MAX_FRAMES - buf->audio_frames;
    memcpy(buf->audio + 2*buf->audio_frames, data, frames*2*sizeof(*data));
    buf->audio_frames += (uint32_t)frames;
    return frames;
}
static void input_poll(void) {}
static int16_t input_state(unsigned port,unsigned device,unsigned index,unsigned id) {
    if (port || device != RETRO_DEVICE_JOYPAD || index) return 0;
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_RIGHT: return !!(keys&1u);
    case RETRO_DEVICE_ID_JOYPAD_LEFT: return !!(keys&2u);
    case RETRO_DEVICE_ID_JOYPAD_UP: return !!(keys&4u);
    case RETRO_DEVICE_ID_JOYPAD_DOWN: return !!(keys&8u);
    case RETRO_DEVICE_ID_JOYPAD_A: return !!(keys&16u);
    case RETRO_DEVICE_ID_JOYPAD_B: return !!(keys&32u);
    case RETRO_DEVICE_ID_JOYPAD_SELECT: return !!(keys&64u);
    case RETRO_DEVICE_ID_JOYPAD_START: return !!(keys&128u);
    case RETRO_DEVICE_ID_JOYPAD_L: return !!(keys&GBA_KEY_L);
    case RETRO_DEVICE_ID_JOYPAD_R: return !!(keys&GBA_KEY_R);
    default: return 0;
    }
}
/* Save only to the explicit hashed path supplied by the parent. Temp file on
 * the card, fsync before rename, never remove or truncate an existing save. */
static bool write_atomic(const char *path, const void *data, size_t len) {
    char tmp[1100];
    if (snprintf(tmp,sizeof(tmp),"%s.tmp.XXXXXX",path) >= (int)sizeof(tmp)) return false;
    int fd=mkstemp(tmp);
    if(fd<0)return false;
    FILE *f=fdopen(fd,"wb");
    if(!f){close(fd);unlink(tmp);return false;}
    bool ok=fwrite(data,1,len,f)==len && fflush(f)==0 && fsync(fd)==0;
    if (fclose(f)!=0) ok=false;
    if (ok) ok=rename(tmp,path)==0;
    if(!ok)unlink(tmp);
    return ok;
}
static bool read_exact(const char *path, void *data, size_t len) {
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    bool ok=fread(data,1,len,f)==len && fgetc(f)==EOF && !ferror(f);
    fclose(f);return ok;
}
// Missing SRAM is normal; an existing file that cannot be safely loaded is
// not. Refuse the whole session instead of later replacing it with blank RAM.
static bool load_ram(const char *path) {
    size_t n=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *ram=retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!ram || !n || n>SAVE_MAX) return false;
    struct stat st;
    if(lstat(path,&st)!=0)return errno==ENOENT;
    if(!S_ISREG(st.st_mode)||st.st_size!=(off_t)n)return false;
    void *p=malloc(n);
    if(!p)return false;
    bool ok=read_exact(path,p,n);
    if(ok)memcpy(ram,p,n);
    free(p);return ok;
}
static bool save_ram(const char *path) {
    size_t n=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *p=retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    return p && n && n<=SAVE_MAX && write_atomic(path,p,n);
}
static bool state_file(const char *path,bool load) {
    size_t n=retro_serialize_size();
    if(!n || n>SAVE_MAX)return false;
    void *p=malloc(n);
    if(!p)return false;
    bool ok=load?(read_exact(path,p,n)&&retro_unserialize(p,n)):
                       (retro_serialize(p,n)&&write_atomic(path,p,n));
    free(p);return ok;
}
static bool reply(int fd,bool ok) {
    gba_reply r={GBA_PROTOCOL_VERSION,ok};
    return send(fd,&r,sizeof(r),MSG_NOSIGNAL)==sizeof(r);
}
/* Args: inherited protocol socket, inherited shared buffer file, ROM path,
 * save RAM path, save-state path, optional BIOS directory. */
int main(int argc,char **argv) {
    if(argc!=7)return 2;
    int sock=atoi(argv[1]), fd=atoi(argv[2]);
    if(sock<3||fd<3||sock==fd)return 2;
    struct stat st;
    if(fstat(fd,&st)!=0||st.st_size!=sizeof(gba_buffer))return 2;
    buf=mmap(NULL,sizeof(*buf),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    close(fd);
    if(buf==MAP_FAILED)return 3;
    bios_dir=argv[6];
    retro_set_environment(env);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();
    struct retro_game_info game={.path=argv[3]};
    bool loaded=retro_load_game(&game);
    if(!loaded){fprintf(stderr,"gba: gpSP rejected ROM\n");reply(sock,false);retro_deinit();return 4;}
    struct retro_system_av_info av={0};retro_get_system_av_info(&av);
    if(av.timing.sample_rate!=GBA_AUDIO_RATE) {
        fprintf(stderr,"gba: unsupported gpSP audio rate %.0f\n",av.timing.sample_rate);
        reply(sock,false);retro_unload_game();retro_deinit();return 5;
    }
    if(!load_ram(argv[4])) {
        fprintf(stderr,"gba: cannot load existing SRAM safely; preserving it and refusing launch\n");
        reply(sock,false);retro_unload_game();retro_deinit();return 5;
    }
    if(!reply(sock,true)){retro_unload_game();retro_deinit();return 5;}
    bool quit=false, valid=true;
    unsigned frames=0;
    // Checkpoint changed SRAM at most every ~10 seconds and on clean exit.
    size_t ram_size=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    uint8_t *old_ram=ram_size<=SAVE_MAX?malloc(ram_size):NULL;
    void *ram=retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if(old_ram&&ram)memcpy(old_ram,ram,ram_size);
    while(!quit) {
        gba_command c;
        ssize_t n=recv(sock,&c,sizeof(c),0);
        if(n!=(ssize_t)sizeof(c)||c.version!=GBA_PROTOCOL_VERSION)break;
        bool ok=true;
        switch(c.op) {
        case GBA_CMD_FRAME:
            keys=c.keys;
            if(frameskip!=!!c.frameskip){frameskip=!!c.frameskip;option_changed=true;}
            buf->audio_frames=0;buf->video_valid=0;
            retro_run();
            if(++frames%600==0 && old_ram && ram && memcmp(old_ram,ram,ram_size)) {
                if(save_ram(argv[4]))memcpy(old_ram,ram,ram_size);
            }
            break;
        case GBA_CMD_SAVE: ok=state_file(argv[5],false);break;
        case GBA_CMD_LOAD: ok=state_file(argv[5],true);break;
        case GBA_CMD_QUIT:
            ok=save_ram(argv[4]);quit=true;break;
        default: valid=false;quit=true;ok=false;break;
        }
        if(!reply(sock,ok))break;
    }
    if(!quit && old_ram && ram && memcmp(old_ram,ram,ram_size)) (void)save_ram(argv[4]);
    free(old_ram);
    retro_unload_game();retro_deinit();
    munmap(buf,sizeof(*buf));close(sock);
    return valid?0:6;
}
