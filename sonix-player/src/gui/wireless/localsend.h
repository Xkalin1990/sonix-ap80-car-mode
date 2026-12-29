// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SONIX_LOCALSEND_PAGE_H
#define SONIX_LOCALSEND_PAGE_H
#include "src/gui/shell/gui.h"
extern lv_obj_t *localsend_screen;
extern lv_image_dsc_t localsend_quick_icon;
void localsend_page_init(gui_config_t *cfg);
void localsend_page_open(bool start);
void localsend_page_stop(void);
#endif
