// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "localsend.h"
#include "src/system/net/localsend_proc.h"
#include "src/system/net/wifi.h"
#include "src/system/net/wifitransfer.h"
#include "src/system/device/system.h"
#include "src/system/device/power.h"
#include "src/system/core/config.h"
#include "src/system/library/library.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/wireless/wifitransfer.h"
#include "src/gui/wireless/wifisettings.h"
#include "src/system/streaming/radio.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/audio/audio.h"
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

lv_obj_t *localsend_screen;
static uint8_t icon_pixels[32*32*4];
lv_image_dsc_t localsend_quick_icon={
 .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_ARGB8888,.w=32,.h=32,.stride=32*4},
 .data_size=sizeof(icon_pixels),.data=icon_pixels
};
static void init_icon(void){
 for(int y=0;y<32;y++)for(int x=0;x<32;x++){
  bool stem=x>=14&&x<=17&&y>=3&&y<=18;
  bool arrow=y>=11&&y<=23&&(abs(x-(16-(22-y)))<=1||abs(x-(16+(22-y)))<=1);
  bool tray=(y>=25&&y<=28&&x>=3&&x<=28)||(y>=20&&y<=28&&((x>=3&&x<=6)||(x>=25&&x<=28)));
  if(stem||arrow||tray)memset(&icon_pixels[(y*32+x)*4],255,4);
 }
}
static lv_obj_t *receiver_toggle,*pin_toggle,*folder_row,*folder_label,*status_label,*accept_row,*reject_row,*progress,*folder_list;
static lv_timer_t *poller;
static char dest[513]="Music/Incoming",browse[513],active_ip[64],pending_id[64];
static bool started,start_on_load,choosing,was_running;
static lv_obj_t *container;
static bool safe_segment(const char *s){
 if(!s||!*s||s[0]=='.'||strlen(s)>240||strpbrk(s,"/\\:<>|\"?*\r\n"))return false;
 size_t len=strlen(s);return s[0]!=' '&&s[len-1]!=' '&&s[len-1]!='.';
}
static bool safe_rel(const char*s){
 if(!s||!*s||strlen(s)>512)return false;
 char copy[513];snprintf(copy,sizeof(copy),"%s",s);
 char *save=NULL,*p=strtok_r(copy,"/",&save);
 if(!p||!strcasecmp(p,"sonix")||s[0]=='/'||strstr(s,"//")||s[strlen(s)-1]=='/')return false;
 for(;p;p=strtok_r(NULL,"/",&save))if(!safe_segment(p))return false;
 return true;
}
static void hide(lv_obj_t *o,bool yes){lv_obj_set_hidden(o,yes);}
static void scan_finished(void){
 if(storage_sd_ready()){storage_card_files_recheck();library_card_returned(storage_sd_root());}
}
static void show_status(const char*s){if(strcmp(lv_label_get_text(status_label),s))lv_label_set_text(status_label,s);}
void localsend_page_stop(void){
 bool was=started||localsend_running();
 localsend_stop();started=false;pending_id[0]=0;
 if(receiver_toggle)lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);
 if(was)scan_finished();
 if(was_running){power_hold_screen_for_view(false);was_running=false;}
 if(status_label)show_status("Receiver off");
 if(accept_row)hide(accept_row,true);
 if(reject_row)hide(reject_row,true);
 if(progress)hide(progress,true);
 if(folder_row)lv_obj_remove_state(folder_row,LV_STATE_DISABLED);
 if(pin_toggle)lv_obj_remove_state(pin_toggle,LV_STATE_DISABLED);
}
static void start_receiver(void){
 if(started)return;
 wifi_status_t wifi;wifi_get_status(&wifi);
 if(wifi.state!=WIFI_STATE_CONNECTED||!wifi_interface_address(active_ip,sizeof(active_ip))){
  show_status("Connect to Wi-Fi first");lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);return;
 }
 if(!storage_sd_ready()){show_status("Insert a writable SD card");lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);return;}
 if(!localsend_memory_ok()){show_status("Not enough available memory. Close other services and retry.");lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);return;}
 if(!localsend_available()){show_status("Receiver missing from SD-card package");lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);return;}
 if(wifitransfer_get_enabled())wifitransfer_page_stop();
 if(radio_is_active())radio_stop();
 else if(audio_get_status()==AUDIO_STATUS_PLAYING)player_key_play_pause();
 streamturn_abandon_all();
 if(!localsend_start(storage_sd_root(),dest,active_ip,lv_obj_has_state(pin_toggle,LV_STATE_CHECKED))){
  show_status("Could not start receiver");lv_obj_remove_state(receiver_toggle,LV_STATE_CHECKED);return;
 }
 started=true;was_running=true;power_hold_screen_for_view(true);
 lv_obj_add_state(receiver_toggle,LV_STATE_CHECKED);
 lv_obj_add_state(folder_row,LV_STATE_DISABLED);lv_obj_add_state(pin_toggle,LV_STATE_DISABLED);
 hide(folder_list,true);choosing=false;lv_obj_clean(folder_list);
 show_status("Starting receiver…");
}
static void toggle_cb(lv_event_t *e){(void)e;if(lv_obj_has_state(receiver_toggle,LV_STATE_CHECKED))start_receiver();else localsend_page_stop();}
static void pin_cb(lv_event_t *e){(void)e;config_set_bool("localsend","pin",lv_obj_has_state(pin_toggle,LV_STATE_CHECKED));config_save();}
static void decision_cb(lv_event_t *e){
 bool accept=(bool)(uintptr_t)lv_event_get_user_data(e);
 if(pending_id[0]&&localsend_decide(pending_id,accept)){hide(accept_row,true);hide(reject_row,true);pending_id[0]=0;}
}
static void label_set_folder(void){lv_label_set_text(folder_label,dest);}
static void choose_current(lv_event_t *e){
 (void)e;if(started||!safe_rel(browse))return;
 snprintf(dest,sizeof(dest),"%s",browse);config_set("localsend","destination",dest);config_save();
 label_set_folder();hide(folder_list,true);choosing=false;
}
static void use_default(lv_event_t *e){
 (void)e;if(started)return;snprintf(browse,sizeof(browse),"Music/Incoming");choose_current(NULL);
}
static void folder_rebuild(void);
static void rebuild_async(void *unused){(void)unused;if(choosing&&!started)folder_rebuild();}
static void folder_click(lv_event_t *e){
 if(started)return;
 const char *name=lv_label_get_text(settingsrow_name_label(lv_event_get_current_target(e)));
 if(!strcmp(name,"..")){
  char *p=strrchr(browse,'/');if(p)*p=0;else browse[0]=0;
 }else if(safe_segment(name)){
  char next[513];int n=snprintf(next,sizeof(next),"%s%s%s",browse,browse[0]?"/":"",name);
  if(n<0||n>512||!safe_rel(next))return;
  snprintf(browse,sizeof(browse),"%s",next);
 }
 lv_async_call(rebuild_async,NULL);
}
static void folder_rebuild(void){
 lv_obj_clean(folder_list);
 lv_obj_t *heading=lv_label_create(folder_list);lv_label_set_text(heading,browse[0]?browse:"SD card");
 lv_obj_set_width(heading,lv_pct(100));lv_label_set_long_mode(heading,LV_LABEL_LONG_WRAP);lv_obj_add_style(heading,&theme_style_text,0);
 if(browse[0]){settingsrow_action(folder_list,"Use this folder",choose_current,NULL);settingsrow_action(folder_list,"..",folder_click,NULL);}
 else settingsrow_action(folder_list,"Use Music/Incoming",use_default,NULL);
 char abs[PATH_MAX];int n=snprintf(abs,sizeof(abs),"%s%s%s",storage_sd_root(),browse[0]?"/":"",browse);
 if(n<0||n>=(int)sizeof(abs))return;
 DIR *d=opendir(abs);if(!d)return;
 struct dirent *de;int count=0;
 while((de=readdir(d))&&count<128){
  if(!safe_segment(de->d_name)||(!browse[0]&&!strcasecmp(de->d_name,"sonix")))continue;
  char entry[PATH_MAX];int l=snprintf(entry,sizeof(entry),"%s/%s",abs,de->d_name);struct stat st;
  if(l<0||l>=(int)sizeof(entry)||lstat(entry,&st)||!S_ISDIR(st.st_mode))continue;
  lv_obj_t *row=settingsrow_add(folder_list,de->d_name,NULL,folder_click,NULL);
  // Folder names are literal data, not translation tags.
  lv_label_set_text(settingsrow_name_label(row),de->d_name);count++;
 }
 closedir(d);
 if(count==128){lv_obj_t *label=lv_label_create(folder_list);lv_label_set_text(label,"First 128 folders shown");lv_obj_add_style(label,&theme_style_text_dim,0);}
}
static void folder_open(lv_event_t *e){
 (void)e;if(started||!storage_sd_ready())return;
 choosing=!choosing;hide(folder_list,!choosing);
 if(choosing){browse[0]=0;folder_rebuild();}else lv_obj_clean(folder_list);
}
static void poll_cb(lv_timer_t *timer){
 (void)timer;if(!started)return;
 char ip[64];wifi_status_t wifi;wifi_get_status(&wifi);
 if(wifi.state==WIFI_STATE_OFF||!wifi_interface_address(ip,sizeof(ip))||strcmp(ip,active_ip)||!storage_sd_ready()||wifitransfer_get_enabled()){
  localsend_page_stop();show_status("Network or SD card changed. Receiver stopped.");return;
 }
 if(!localsend_running()){localsend_page_stop();show_status("Receiver stopped unexpectedly");return;}
 localsend_status_t s;if(!localsend_status(&s))return;
 char msg[400];const char *pin=s.pin[0]?s.pin:"Off";
 bool pending=!strcmp(s.state,"pending");
 if(pending&&strcmp(pending_id,s.session)){
  snprintf(pending_id,sizeof(pending_id),"%s",s.session);hide(accept_row,false);hide(reject_row,false);
 }
 if(!pending){pending_id[0]=0;hide(accept_row,true);hide(reject_row,true);}
 bool receiving=!strcmp(s.state,"receiving");
 hide(progress,!receiving);
 if(pending){
  snprintf(msg,sizeof(msg),"Incoming transfer from %s\n%.1f MB\nAccept or decline below.",s.sender,(double)s.total/1048576.);
 }else if(receiving){
  int pct=s.total? (int)(100.0*(double)s.received/(double)s.total):100;
  if(pct>100)pct=100;
  lv_bar_set_value(progress,pct,LV_ANIM_OFF);
  snprintf(msg,sizeof(msg),"Receiving from %s\n%.1f / %.1f MB",s.sender,(double)s.received/1048576.,(double)s.total/1048576.);
 }else if(!strcmp(s.state,"retrying")){
  snprintf(msg,sizeof(msg),"A file was interrupted.\nRetry the file or start a new transfer.\nCompleted files kept.\nPIN: %s",pin);
 }else if(!strcmp(s.state,"complete")){
  snprintf(msg,sizeof(msg),"Transfer complete.\nReady for another transfer.\nPIN: %s",pin);
 }else if(!strcmp(s.state,"failed")||!strcmp(s.state,"canceled")){
  snprintf(msg,sizeof(msg),"Transfer interrupted.\nCompleted files kept.\nPIN: %s",pin);
 }else{
  snprintf(msg,sizeof(msg),"Ready to receive\nAP80 Pro Max\n%s\nPIN: %s",active_ip,pin);
 }
 show_status(msg);
}
static void loaded(lv_event_t *e){(void)e;lv_timer_resume(poller);if(start_on_load){start_on_load=false;start_receiver();}}
static void unloaded(lv_event_t *e){(void)e;lv_timer_pause(poller);localsend_page_stop();choosing=false;hide(folder_list,true);lv_obj_clean(folder_list);}
void localsend_page_open(bool start){
 start_on_load=start;
 if(lv_screen_active()==localsend_screen){if(start)start_receiver();}
 else switch_screen(localsend_screen);
}
void localsend_page_init(gui_config_t *cfg){
 init_icon();
 const char *saved=config_get("localsend","destination",dest);if(saved!=dest&&safe_rel(saved))snprintf(dest,sizeof(dest),"%s",saved);
 container=settingsrow_page(localsend_screen,cfg,"LocalSend");
 settingsrow_toggle(container,"Receive files",&receiver_toggle,toggle_cb);
 settingsrow_toggle(container,"Require PIN",&pin_toggle,pin_cb);
 if(config_get_bool("localsend","pin",false))lv_obj_add_state(pin_toggle,LV_STATE_CHECKED);
 folder_row=settingsrow_add(container,"Download folder",NULL,folder_open,NULL);
 folder_label=lv_label_create(container);lv_obj_set_width(folder_label,lv_pct(100));lv_label_set_long_mode(folder_label,LV_LABEL_LONG_WRAP);lv_obj_add_style(folder_label,&theme_style_text_dim,0);label_set_folder();
 folder_list=lv_obj_create(container);lv_obj_set_width(folder_list,lv_pct(100));lv_obj_set_height(folder_list,LV_SIZE_CONTENT);lv_obj_set_flex_flow(folder_list,LV_FLEX_FLOW_COLUMN);
 lv_obj_set_style_bg_opa(folder_list,LV_OPA_TRANSP,0);lv_obj_set_style_border_width(folder_list,0,0);lv_obj_set_style_pad_all(folder_list,0,0);hide(folder_list,true);
 status_label=lv_label_create(container);lv_obj_set_width(status_label,lv_pct(100));lv_label_set_long_mode(status_label,LV_LABEL_LONG_WRAP);lv_obj_add_style(status_label,&theme_style_text,0);lv_obj_set_style_text_font(status_label,&font_ui_22,0);lv_obj_set_style_text_align(status_label,LV_TEXT_ALIGN_CENTER,0);show_status("Receiver off");
 progress=lv_bar_create(container);lv_obj_set_width(progress,lv_pct(100));lv_obj_set_height(progress,8);lv_bar_set_range(progress,0,100);hide(progress,true);
 accept_row=settingsrow_action(container,"Accept transfer",decision_cb,(void*)1);hide(accept_row,true);
 reject_row=settingsrow_action(container,"Decline transfer",decision_cb,NULL);hide(reject_row,true);
 settingsrow_add(container,"wi_fi_settings",NULL,switch_screen_cb,wifisettings_screen);
 poller=lv_timer_create(poll_cb,500,NULL);lv_timer_pause(poller);
 lv_obj_add_event_cb(localsend_screen,loaded,LV_EVENT_SCREEN_LOADED,NULL);
 lv_obj_add_event_cb(localsend_screen,unloaded,LV_EVENT_SCREEN_UNLOADED,NULL);
}

#ifdef HOST_BUILD
#include <assert.h>
void localsend_page_test(void){
 assert(localsend_screen&&receiver_toggle&&folder_row&&pin_toggle);
 assert(!started&&!localsend_running());
 snprintf(browse,sizeof(browse),"Music/Incoming");
 choose_current(NULL);
 assert(!strcmp(config_get("localsend","destination",""),"Music/Incoming"));
 assert(!strcmp(lv_label_get_text(folder_label),"Music/Incoming"));
 assert(!safe_rel("sonix/boot")&&!safe_rel("../outside"));
 fprintf(stderr,"LSTEST: destination persistence and safe selection OK\n");
}
#endif
