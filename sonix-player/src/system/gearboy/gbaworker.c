/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "gbaworker.h"
#include "src/system/net/localsend_proc.h"
#include "src/system/device/sonixpkg.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

struct gba_worker { pid_t pid; int sock; gba_buffer *buf; bool healthy; };
bool gba_is_rom(const char *path) {
    size_t n=path?strlen(path):0;
    return n>4 && !strcasecmp(path+n-4,".gba");
}
static bool memory_ok(void) {
#ifdef HOST_BUILD
    return true;
#else
    if(localsend_running()) {
        fprintf(stderr,"gba: stop LocalSend before playing (shared memory budget)\n");
        return false;
    }
    FILE *f=fopen("/proc/meminfo","r");
    if(!f){fprintf(stderr,"gba: read meminfo: %s\n",strerror(errno));return false;}
    unsigned long kb=0,free_kb=0;bool available=false;char line[160];
    while(fgets(line,sizeof(line),f)){
        if(sscanf(line,"MemAvailable: %lu kB",&kb)==1){available=true;break;}
        (void)sscanf(line,"MemFree: %lu kB",&free_kb);
    }
    fclose(f);
    // Older embedded kernels lack MemAvailable. As with LocalSend, use the
    // conservative MemFree value instead of treating a missing field as 0.
    if(!available)kb=free_kb;
    // The 4 MiB paging cache is 2 MiB smaller than gba.1; preserve
    // its original 10 MiB reserve for executable, JIT, audio and the OS.
    fprintf(stderr,"gba: memory %s %lu KiB (need 14336)\n",
            available?"available":"free (legacy kernel)",kb);
    return kb>=14*1024;
#endif
}
static bool receive(gba_worker *w,int ms) {
    struct pollfd p={.fd=w->sock,.events=POLLIN};int n;
    do { n=poll(&p,1,ms); } while(n<0&&errno==EINTR);
    gba_reply r;
    if(n!=1 || !(p.revents&POLLIN) ||
       recv(w->sock,&r,sizeof(r),0)!=sizeof(r) || r.version!=GBA_PROTOCOL_VERSION) {
        w->healthy=false; return false;
    }
    __sync_synchronize();
    return r.ok!=0;
}
static bool request(gba_worker *w,unsigned op,uint16_t keys,bool skip,int ms) {
    if(!w||!w->healthy)return false;
    gba_command c={GBA_PROTOCOL_VERSION,op,keys,skip};
    if(send(w->sock,&c,sizeof(c),MSG_NOSIGNAL)!=sizeof(c)){w->healthy=false;return false;}
    return receive(w,ms);
}
static bool path_for(char *out,size_t cap,const char *rom,const char *saves,const char *ext) {
    // Include complete card-relative path to distinguish same basenames.
    uint64_t hash=UINT64_C(14695981039346656037);
    const char *suffix="/Games/Saves";
    size_t n=strlen(saves),sn=strlen(suffix);
    const char *key=rom;
    if(n>sn && !strcmp(saves+n-sn,suffix) && !strncmp(saves,rom,n-sn) && rom[n-sn]=='/')
        key=rom+n-sn+1;
    for(const unsigned char *p=(const unsigned char *)key;*p;p++){hash^=*p;hash*=UINT64_C(1099511628211);}
    char name[65];const char *base=strrchr(rom,'/');base=base?base+1:rom;
    size_t used=0;
    while(*base&&used<sizeof(name)-1){
        unsigned char c=(unsigned char)*base++;
        name[used++]=((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||
            c=='-'||c=='_'||c=='.')?c:'_';
    }
    name[used]=0;
    return snprintf(out,cap,"%s/%s-%016llx.%s",saves,name,(unsigned long long)hash,ext)<(int)cap;
}
static bool ensure_saves(const char *saves) {
    char p[600];if(!saves||!saves[0]||strlen(saves)>=sizeof(p))return false;
    strcpy(p,saves);char *slash=strrchr(p,'/');
    if(slash){*slash=0;if(mkdir(p,0755)!=0&&errno!=EEXIST)return false;*slash='/';}
    if(mkdir(p,0755)!=0&&errno!=EEXIST)return false;
    struct stat st;return stat(p,&st)==0&&S_ISDIR(st.st_mode);
}
gba_worker *gba_worker_start(const char *rom,const char *saves) {
    if(!gba_is_rom(rom)){fprintf(stderr,"gba: raw .gba file required\n");return NULL;}
    if(!memory_ok())return NULL;
    if(!ensure_saves(saves)){fprintf(stderr,"gba: cannot create/open save directory: %s\n",strerror(errno));return NULL;}
    struct stat st;
    if(stat(rom,&st)!=0){fprintf(stderr,"gba: cannot stat ROM: %s\n",strerror(errno));return NULL;}
    if(!S_ISREG(st.st_mode)||st.st_size<192||st.st_size>32*1024*1024){
        fprintf(stderr,"gba: invalid ROM type or size (%lld bytes)\n",(long long)st.st_size);return NULL;
    }
    fprintf(stderr,"gba: raw ROM size %lld bytes\n",(long long)st.st_size);
    char program[1024],ram[1024],state[1024],bios[600];
#ifdef HOST_BUILD
    const char *override=getenv("SONIX_GBA_WORKER");
    if(override&&*override){
        if(snprintf(program,sizeof(program),"%s",override)>=(int)sizeof(program))return NULL;
    }else
#endif
    {
        // AP80's VFAT mount reports "/sonix/sonix_player" from procfs
        // rather than the actual card pathname. Reuse the inode-verified
        // resolver already used by the installed LocalSend helper/updater.
        if(!sonixpkg_exe_path(program,sizeof(program))){
            fprintf(stderr,"gba: cannot resolve installed player path\n");return NULL;
        }
        char *slash=strrchr(program,'/');if(!slash)return NULL;
        size_t offset=(size_t)(slash-program)+1;
        if(offset+sizeof("sonix-gba")>sizeof(program))return NULL;
        strcpy(program+offset,"sonix-gba");
    }
    if(access(program,X_OK)!=0){
        fprintf(stderr,"gba: helper not executable at %s: %s\n",program,strerror(errno));return NULL;
    }
    if(!path_for(ram,sizeof(ram),rom,saves,"sav") ||
       !path_for(state,sizeof(state),rom,saves,"state1"))return NULL;
    fprintf(stderr,"gba: starting installed helper %s\n",program);
    if(snprintf(bios,sizeof(bios),"%s/../BIOS",saves)>=(int)sizeof(bios))return NULL;
    int sock[2];if(socketpair(AF_UNIX,SOCK_SEQPACKET,0,sock)){fprintf(stderr,"gba: socketpair: %s\n",strerror(errno));return NULL;}
    char temp[]="/tmp/sonix-gba-XXXXXX";
    int fd=mkstemp(temp);if(fd<0){fprintf(stderr,"gba: temporary shared file: %s\n",strerror(errno));close(sock[0]);close(sock[1]);return NULL;}
    unlink(temp);
    if(ftruncate(fd,sizeof(gba_buffer))!=0){fprintf(stderr,"gba: ftruncate: %s\n",strerror(errno));close(fd);close(sock[0]);close(sock[1]);return NULL;}
    gba_buffer *shared=mmap(NULL,sizeof(*shared),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(shared==MAP_FAILED){fprintf(stderr,"gba: mmap: %s\n",strerror(errno));close(fd);close(sock[0]);close(sock[1]);return NULL;}
    gba_worker *w=calloc(1,sizeof(*w));
    if(!w){munmap(shared,sizeof(*shared));close(fd);close(sock[0]);close(sock[1]);return NULL;}
    // Prepare argument strings before fork; child does only async-safe calls
    // before exec and never touches LVGL, ALSA, or other parent state.
    char sock_arg[16],fd_arg[16];
    snprintf(sock_arg,sizeof(sock_arg),"%d",sock[1]);snprintf(fd_arg,sizeof(fd_arg),"%d",fd);
    fcntl(sock[0],F_SETFD,FD_CLOEXEC);
    pid_t pid=fork();
    if(pid==0){
        // The player may still be closing its PCM; don't let the helper keep
        // any ordinary Sonix descriptors alive across exec.
        for(int i=3;i<1024;++i)if(i!=sock[1]&&i!=fd)close(i);
        execl(program,program,sock_arg,fd_arg,rom,ram,state,bios,(char *)NULL);
        // Async-signal-safe diagnostic: never call stdio/malloc after fork.
        static const char msg[]="gba: exec of installed helper failed\n";
        (void)write(STDERR_FILENO,msg,sizeof(msg)-1);_exit(127);}
    close(sock[1]);close(fd);
    w->sock=sock[0];w->buf=shared;w->pid=pid;w->healthy=pid>0;
    if(!w->healthy||!receive(w,5000)){
        fprintf(stderr,"gba: helper launch/handshake failed%s\n",w->healthy?" (ROM or save rejected)":" (exec, crash or timeout)");
        gba_worker_stop(w);return NULL;
    }
    fprintf(stderr,"gba: helper started successfully\n");
    return w;
}
bool gba_worker_frame(gba_worker *w,uint16_t keys,bool frameskip,uint16_t *pixels,int16_t *audio,int *frames,bool *new_video) {
    if(!request(w,GBA_CMD_FRAME,keys,frameskip,1500) || w->buf->audio_frames>GBA_AUDIO_MAX_FRAMES)return false;
    *new_video=w->buf->video_valid!=0;
    if(*new_video)memcpy(pixels,w->buf->video,sizeof(w->buf->video));
    *frames=(int)w->buf->audio_frames;
    memcpy(audio,w->buf->audio,(size_t)*frames*2*sizeof(*audio));
    return true;
}
bool gba_worker_state(gba_worker *w,bool load){return request(w,load?GBA_CMD_LOAD:GBA_CMD_SAVE,0,false,2500);}
void gba_worker_stop(gba_worker *w) {
    if(!w)return;
    if(w->healthy&&!request(w,GBA_CMD_QUIT,0,false,2000))
        fprintf(stderr,"gba: clean save/exit failed\n");
    shutdown(w->sock,SHUT_RDWR);close(w->sock);
    if(w->pid>0){
        int status;pid_t rc;
        do{rc=waitpid(w->pid,&status,WNOHANG);}while(rc<0&&errno==EINTR);
        for(int i=0;rc==0&&i<20;i++){
            usleep(10000);
            do{rc=waitpid(w->pid,&status,WNOHANG);}while(rc<0&&errno==EINTR);
        }
        if(rc==0){kill(w->pid,SIGKILL);do{rc=waitpid(w->pid,&status,0);}while(rc<0&&errno==EINTR);}
        if(rc==w->pid){
            if(WIFSIGNALED(status))fprintf(stderr,"gba: helper killed by signal %d\n",WTERMSIG(status));
            else if(WIFEXITED(status)&&WEXITSTATUS(status))fprintf(stderr,"gba: helper exited %d\n",WEXITSTATUS(status));
        }
    }
    munmap(w->buf,sizeof(*w->buf));free(w);
}
