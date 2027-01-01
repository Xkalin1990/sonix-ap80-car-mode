#ifndef CARPLAYER_H
#define CARPLAYER_H

#include "src/gui/shell/gui.h"

// Dedicated Now Playing page. It never changes the normal player's style.
void carplayer_init(gui_config_t *cfg);
bool carplayer_is_active(void);
bool carplayer_is_screen(const lv_obj_t *scr);
void carplayer_set_active(bool active);
void carplayer_notify_update(void);

// The main player owns decoded cover pixels. Drop the borrowed descriptor
// before it frees or replaces them, even when a track changes between ticks.
void carplayer_release_cover(void);

extern lv_image_dsc_t carplayer_quick_icon;
#ifdef HOST_BUILD
void carplayer_test_stay(void);
void carplayer_test_transport(const char *a,const char *b,const char *c);
#endif

#endif
