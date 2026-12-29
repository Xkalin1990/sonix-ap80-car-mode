// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "localsend_proc.h"
#include "src/system/device/sonixpkg.h"
#include "src/system/device/system.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pid_t child;
static char state_dir[PATH_MAX];
static void cleanup(void) {
 if(!state_dir[0])return;
 const char *files[]={"status","status.tmp","decision","decision.tmp"};
 char p[PATH_MAX+32];
 for(size_t i=0;i<sizeof(files)/sizeof(files[0]);i++){
  snprintf(p,sizeof(p),"%s/%s",state_dir,files[i]);unlink(p);
 }
 rmdir(state_dir);state_dir[0]=0;
}
static bool alive(void) {
 if(child<=0)return false;
 int status;
 pid_t ret=waitpid(child,&status,WNOHANG);
 if(ret==child || (ret<0 && errno==ECHILD)){child=0;cleanup();return false;}
 return true;
}
static bool helper(char *p,size_t n) {
#ifdef HOST_BUILD
 const char *override=getenv("SONIX_LOCALSEND_HELPER");
 if(override && override[0])return snprintf(p,n,"%s",override)<(int)n && access(p,X_OK)==0;
#endif
 char exe[PATH_MAX];
 if(!sonixpkg_exe_path(exe,sizeof(exe)))return false;
 char *end=strrchr(exe,'/');if(!end)return false;*end=0;
 return snprintf(p,n,"%s/sonix-localsend",exe)<(int)n && access(p,X_OK)==0;
}
bool localsend_available(void){char p[PATH_MAX];return helper(p,sizeof(p));}
bool localsend_memory_ok(void){
#ifdef HOST_BUILD
 return true;
#else
 // Sonix and the helper share the player's 64 MiB of RAM. Avoid starting
 // an additional process when the Linux kernel estimates little headroom.
 FILE *f=fopen("/proc/meminfo","r");if(!f)return false;
 char line[160];unsigned long avail=0,free_kb=0;bool found=false;
 while(fgets(line,sizeof(line),f)){
  if(sscanf(line,"MemAvailable: %lu kB",&avail)==1){found=true;break;}
  (void)sscanf(line,"MemFree: %lu kB",&free_kb);
 }
 fclose(f);return (found?avail:free_kb)>=12*1024;
#endif
}
bool localsend_running(void){pthread_mutex_lock(&lock);bool yes=alive();pthread_mutex_unlock(&lock);return yes;}
bool localsend_start(const char *root,const char *dest,const char *ip,bool pin) {
 pthread_mutex_lock(&lock);
 if(alive()){pthread_mutex_unlock(&lock);return true;}
 char exe[PATH_MAX];
 bool ok=false;
 if(!root||!dest||!ip||!*ip||!storage_sd_ready()||!localsend_memory_ok()||!helper(exe,sizeof(exe)))goto done;
 snprintf(state_dir,sizeof(state_dir),"/tmp/sonix-localsend-XXXXXX");
 if(!mkdtemp(state_dir)){state_dir[0]=0;goto done;}
 char parent[32];snprintf(parent,sizeof(parent),"%ld",(long)getpid());
 char *argv[]={exe,"-root",(char*)root,"-destination",(char*)dest,"-ip",(char*)ip,"-state",state_dir,"-parent",parent,pin?"-pin=true":"-pin=false",NULL};
 // A restrained Go runtime; no extra native libraries on the AP80.
 size_t count=0;while(environ[count])count++;
 char **env=calloc(count+4,sizeof(*env));if(!env){cleanup();goto done;}
 size_t j=0;
 for(size_t i=0;i<count;i++){
  if(strncmp(environ[i],"GOMEMLIMIT=",11)&&strncmp(environ[i],"GOGC=",5)&&strncmp(environ[i],"GOMAXPROCS=",11))env[j++]=environ[i];
 }
 env[j++]="GOMEMLIMIT=10MiB";env[j++]="GOGC=40";env[j++]="GOMAXPROCS=1";
 int rc=posix_spawn(&child,exe,NULL,NULL,argv,env);free(env);
 if(rc!=0){child=0;cleanup();goto done;}
 ok=true;
done:
 pthread_mutex_unlock(&lock);
 return ok;
}
void localsend_stop(void) {
 pthread_mutex_lock(&lock);
 if(alive()){
  kill(child,SIGTERM);
  // Signal shuts the sockets first, waits for active handlers to clean
  // partial files. Never leave a writer attached during USB export.
  for(unsigned i=0;i<150&&alive();i++)usleep(20000);
  if(alive()){kill(child,SIGKILL);while(waitpid(child,NULL,0)<0&&errno==EINTR){} child=0;}
 }
 cleanup();pthread_mutex_unlock(&lock);
}
static void line(FILE *f,char *v,size_t n) {
 if(!fgets(v,(int)n,f)){v[0]=0;return;}
 size_t len=strlen(v);if(len&&v[len-1]=='\n')v[len-1]=0;
}
bool localsend_status(localsend_status_t *out) {
 pthread_mutex_lock(&lock);
 memset(out,0,sizeof(*out));bool ok=false;
 if(alive()){
  char p[PATH_MAX+16];snprintf(p,sizeof(p),"%s/status",state_dir);
  FILE *f=fopen(p,"r");if(f){
   char v[32];
   line(f,out->state,sizeof(out->state));line(f,out->session,sizeof(out->session));
   line(f,out->pin,sizeof(out->pin));line(f,out->sender,sizeof(out->sender));
   line(f,v,sizeof(v));out->received=strtoull(v,NULL,10);
   line(f,v,sizeof(v));out->total=strtoull(v,NULL,10);
   fclose(f);ok=true;
  }
 }
 pthread_mutex_unlock(&lock);return ok;
}
bool localsend_decide(const char *session,bool accept) {
 if(!session || strlen(session)!=48 || strspn(session,"0123456789abcdef")!=48)return false;
 pthread_mutex_lock(&lock);bool ok=false;
 if(alive()){
  char from[PATH_MAX+16],to[PATH_MAX+16];
  snprintf(from,sizeof(from),"%s/decision.tmp",state_dir);snprintf(to,sizeof(to),"%s/decision",state_dir);
  FILE *f=fopen(from,"w");
  if(f){int wrote=fprintf(f,"%s %s\n",session,accept?"accept":"reject");int closed=fclose(f);ok=wrote>0&&closed==0&&rename(from,to)==0;}
 }
 pthread_mutex_unlock(&lock);return ok;
}
