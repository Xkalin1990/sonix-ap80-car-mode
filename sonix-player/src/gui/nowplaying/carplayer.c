/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "carplayer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/topbar.h"
#include "src/system/bluetooth/bluetooth.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/device/power.h"
#include "src/system/playback/device_state.h"
#include "src/system/playback/playlist.h"
#include "src/system/remote/dlna.h"
#include "src/system/streaming/radio.h"

// An independent, opaque, deliberately high-contrast page. No animation,
// blurred background, marquee or artwork decoding in its own tick.
static lv_obj_t *screen, *origin;
static bool origin_player, stay_on;
static lv_timer_t *tick;
static lv_obj_t *title_label, *artist_label, *cover_img, *cover_note;
static lv_obj_t *progress, *elapsed_label, *duration_label;
static lv_obj_t *prev_btn, *prev_img, *play_btn, *play_img, *next_btn, *next_img;
static lv_obj_t *stay_switch, *bt_label, *mode_btn, *mode_img, *mode_label;
static const lv_image_dsc_t *cover_shown;
static char last_title[512], last_artist[256], last_bt[96];
static int metadata_y, metadata_width;
static bool metadata_valid;
static const unsigned bg = 0x101215, card = 0x24282e, soft = 0xb6bdc7,
					  ink = 0xf4f6f8, accent = 0xadd6ff;

// A small original front-view car glyph, encoded as a 32x32 alpha mask,
// rendered in ARGB8888 so both normal and dotted control centres can tint it.
static uint8_t car_icon_pixels[32 * 32 * 4];
lv_image_dsc_t carplayer_quick_icon = {
	.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,
			   .w = 32, .h = 32, .stride = 32 * 4},
	.data_size = sizeof(car_icon_pixels), .data = car_icon_pixels,
};

static void icon_init(void) {
	for (int y = 0; y < 32; ++y) {
		for (int x = 0; x < 32; ++x) {
			bool roof = (y >= 5 && y <= 7 && x >= 10 && x <= 21) ||
				(y >= 7 && y <= 13 && (abs(x - (10 - (y - 7) / 2)) <= 1 ||
					abs(x - (21 + (y - 7) / 2)) <= 1));
			bool body = ((y >= 13 && y <= 15) || (y >= 23 && y <= 25)) && x >= 4 && x <= 27;
			bool edge = y >= 15 && y <= 24 && ((x >= 4 && x <= 6) || (x >= 25 && x <= 27));
			bool lights = y >= 18 && y <= 20 && ((x >= 8 && x <= 11) || (x >= 20 && x <= 23));
			bool wheels = y >= 25 && y <= 28 && ((x >= 6 && x <= 10) || (x >= 21 && x <= 25));
			uint8_t *p = &car_icon_pixels[(y * 32 + x) * 4];
			p[0] = p[1] = p[2] = 255;
			p[3] = roof || body || edge || lights || wheels ? 255 : 0;
		}
	}
}

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h, unsigned color, int radius) {
	lv_obj_t *obj = lv_obj_create(parent);
	lv_obj_remove_style_all(obj);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_style_radius(obj, radius, 0);
	lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *font,
					   unsigned color, const char *text) {
	lv_obj_t *obj = lv_label_create(parent);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	lv_obj_set_style_text_font(obj, font, 0);
	lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
	lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
	lv_label_set_text(obj, text);
	return obj;
}
static void text_if_changed(lv_obj_t *obj, const char *text) {
	if (strcmp(lv_label_get_text(obj), text)) lv_label_set_text(obj, text);
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, bool primary,
						lv_event_cb_t cb) {
	lv_obj_t *obj = lv_button_create(parent);
	lv_obj_remove_style_all(obj);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	lv_obj_set_style_radius(obj, 16, 0);
	lv_obj_set_style_bg_color(obj, lv_color_hex(primary ? accent : card), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_70, LV_STATE_PRESSED);
	lv_obj_set_style_opa(obj, LV_OPA_40, LV_STATE_DISABLED);
	lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, NULL);
	return obj;
}
static lv_obj_t *glyph(lv_obj_t *parent, const lv_image_dsc_t *src, unsigned color) {
	lv_obj_t *img = lv_image_create(parent);
	lv_image_set_src(img, src);
	lv_obj_set_style_image_recolor(img, lv_color_hex(color), 0);
	lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
	lv_obj_center(img);
	return img;
}
static void set_glyph(lv_obj_t *obj, const lv_image_dsc_t *src) {
	if (lv_image_get_src(obj) != src) lv_image_set_src(obj, src);
}

static void fmt_time(char *out, size_t size, double secs) {
	// A damaged file or a live source may have no duration; don't convert
	// NaN or a corrupt double into an undefined integer.
	unsigned s = isfinite(secs) && secs > 0 ? (unsigned)fmin(secs, 3599999.0) : 0;
	if (s >= 3600) snprintf(out, size, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
	else snprintf(out, size, "%u:%02u", s / 60, s % 60);
}

void carplayer_release_cover(void) {
	if (!cover_img || !cover_shown) return;
	lv_image_set_src(cover_img, NULL);
	lv_obj_set_hidden(cover_img, true);
	lv_obj_set_hidden(cover_note, false);
	cover_shown = NULL;
}

bool carplayer_is_active(void) {
	return screen && lv_screen_active() == screen;
}

bool carplayer_is_screen(const lv_obj_t *scr) {
	return screen && scr == screen;
}

void carplayer_notify_update(void) {
	if (carplayer_is_active() && tick) lv_timer_ready(tick);
}

static void refresh_mode(bool allowed) {
	const lv_image_dsc_t *icon = &icon_repeat_off;
	const char *mode = "car_mode_normal";
	switch (playlist_get_mode()) {
	case PLAYBACK_MODE_STOP_AFTER: icon = &icon_repeat_stop; mode = "car_mode_stop_after"; break;
	case PLAYBACK_MODE_REPEAT_ALL: icon = &icon_repeat_all; mode = "car_mode_repeat_all"; break;
	case PLAYBACK_MODE_REPEAT_ONE: icon = &icon_repeat_one; mode = "car_mode_repeat_one"; break;
	case PLAYBACK_MODE_SHUFFLE: icon = &icon_shuffle; mode = "car_mode_shuffle"; break;
	case PLAYBACK_MODE_SHUFFLE_REPEAT: icon = &icon_shuffle_repeat; mode = "car_mode_shuffle_repeat"; break;
	default: break;
	}
	set_glyph(mode_img, icon);
	text_if_changed(mode_label, tr(mode));
	lv_obj_set_state(mode_btn, LV_STATE_DISABLED, !allowed);
}

static void update_metadata(const char *title,const char *artist) {
	if (!artist) artist = "";
	// LV_LABEL_LONG_DOT rewrites the label text buffer in place, so compare
	// against our cached raw strings rather than lv_label_get_text() to avoid
	// re-setting ellipsized labels on every 500 ms tick.
	char title_buf[sizeof(last_title)];
	snprintf(title_buf, sizeof(title_buf), "%s", title);
	if (!metadata_valid || strcmp(last_title, title_buf) != 0) {
		memcpy(last_title, title_buf, sizeof(last_title));
		lv_label_set_text(title_label, title);
		// Both metadata lines form one block. Reserve the second title line
		// only when the track needs it, rather than leaving a blank line.
		lv_point_t title_size;
		lv_text_get_size(&title_size, title, &font_ui_24_bold, 0, 0,
			metadata_width, LV_TEXT_FLAG_NONE);
		// SCREEN_LOADED can run before LVGL computes positions. Use the
		// known layout coordinates instead of stale cached geometry.
		lv_obj_set_y(artist_label, metadata_y +
			(title_size.y > 32 ? 66 : 36));
	}
	char artist_buf[sizeof(last_artist)];
	snprintf(artist_buf, sizeof(artist_buf), "%s", artist);
	if (!metadata_valid || strcmp(last_artist, artist_buf) != 0) {
		memcpy(last_artist, artist_buf, sizeof(last_artist));
		lv_label_set_text(artist_label, artist);
	}
	metadata_valid = true;
}

static void refresh(void) {
	if (!carplayer_is_active()) return;
	device_state_t st;
	device_state_get(&st);
	const char *title = tr("quickpanel_no_track"), *artist = "";
	if (st.live) {
		title = st.metadata.title[0] ? st.metadata.title : tr("car_live");
		artist = st.metadata.artist;
	} else if (st.current_file[0]) {
		const char *slash = strrchr(st.current_file, '/');
		title = st.metadata.title[0] ? st.metadata.title : (slash ? slash + 1 : st.current_file);
		artist = metadata_shown_artist(&st.metadata);
	}
	update_metadata(title,artist);
	const lv_image_dsc_t *cover = player_cover_image();
	if (cover != cover_shown) {
		carplayer_release_cover();
		if (cover) {
			cover_shown = cover;
			lv_image_set_src(cover_img, cover);
			lv_obj_set_hidden(cover_img, false);
			lv_obj_set_hidden(cover_note, true);
		}
	}

	const bool valid = !st.live && isfinite(st.progress_total_secs) && st.progress_total_secs > 0.1;
	const double pos = isfinite(st.progress_current_secs) ? st.progress_current_secs : 0.0;
	int value = valid ? (int)(fmax(0.0, fmin(1.0, pos / st.progress_total_secs)) * 1000.0) : 0;
	if (lv_bar_get_value(progress) != value) lv_bar_set_value(progress, value, LV_ANIM_OFF);
	char t[24];
	if (valid) {
		fmt_time(t, sizeof(t), pos); text_if_changed(elapsed_label, t);
		fmt_time(t, sizeof(t), st.progress_total_secs); text_if_changed(duration_label, t);
	} else {
		text_if_changed(elapsed_label, st.live ? tr("car_live") : "--:--");
		text_if_changed(duration_label, "");
	}
	const lv_image_dsc_t *p = &icon_skip_back_large, *n = &icon_skip_forward_large;
	player_skip_icons(&p, &n);
	set_glyph(prev_img, p); set_glyph(next_img, n);
	set_glyph(play_img, st.status == AUDIO_STATUS_PLAYING ?
			  (st.live ? &icon_stop : &icon_pause_large) : &icon_play_large);
	bool has_source = st.live || st.current_file[0] != '\0';
	bool connecting = st.live && radio_is_connecting();
	bool allow_steps = !st.live || radio_can_step();
	lv_obj_set_state(prev_btn, LV_STATE_DISABLED, !has_source || connecting || !allow_steps);
	lv_obj_set_state(next_btn, LV_STATE_DISABLED, !has_source || connecting || !allow_steps);
	lv_obj_set_state(play_btn, LV_STATE_DISABLED, !has_source || connecting);
	refresh_mode(!st.live && !playlist_is_ordered() && !dlna_owns_playback());

	bt_state_t bt = bluetooth_get_state();
	char bt_buf[96];
	if (bt == BT_STATE_CONNECTED) {
		bt_device_t dev;
		if (bluetooth_connected_device(&dev) && dev.name[0]) {
			snprintf(bt_buf, sizeof(bt_buf), "%s", dev.name);
		} else {
			snprintf(bt_buf, sizeof(bt_buf), "%s", tr("car_bt_connected"));
		}
	} else if (bt == BT_STATE_ON || bluetooth_busy()) {
		snprintf(bt_buf, sizeof(bt_buf), "%s", tr("car_bt_ready"));
	} else {
		snprintf(bt_buf, sizeof(bt_buf), "%s", tr("car_bt_off"));
	}
	if (strcmp(last_bt, bt_buf) != 0) {
		snprintf(last_bt, sizeof(last_bt), "%s", bt_buf);
		lv_label_set_text(bt_label, bt_buf);
	}
}

static void poll_cb(lv_timer_t *timer) { (void)timer; refresh(); }
static void prev_cb(lv_event_t *e) { (void)e; if(dlna_owns_playback()) player_key_prev(); else player_screen_prev(); refresh(); }
static void play_cb(lv_event_t *e) { (void)e; player_key_play_pause(); refresh(); }
static void next_cb(lv_event_t *e) { (void)e; if(dlna_owns_playback()) player_key_next(); else player_screen_next(); refresh(); }

static void mode_cb(lv_event_t *e) {
	(void)e;
	if (lv_obj_has_state(mode_btn, LV_STATE_DISABLED)) return;
	playlist_cycle_mode();
	player_mode_changed();
	refresh();
}

static void stay_changed(lv_event_t *e) {
	(void)e;
	stay_on = lv_obj_has_state(stay_switch, LV_STATE_CHECKED);
	config_set_bool("car_mode", "stay_on", stay_on);
	config_save();
	power_hold_screen_for_car(carplayer_is_active() && stay_on);
}
static void loaded(lv_event_t *e) {
	(void)e;
	metadata_valid = false;
	last_bt[0] = '\0';
	topbar_tint_on_screen(screen, true, lv_color_hex(bg), lv_color_hex(ink));
	power_hold_screen_for_car(stay_on);
	lv_timer_resume(tick);
	refresh();
}
static void unloaded(lv_event_t *e) {
	(void)e;
	lv_timer_pause(tick);
	carplayer_release_cover();
	power_hold_screen_for_car(false);
	topbar_tint_on_screen(screen, false, lv_color_hex(bg), lv_color_hex(ink));
}

void carplayer_set_active(bool active) {
	if (!screen || active == carplayer_is_active()) return;
	if (active) {
		if (quickpanel_blocked()) return;
		origin_player = player_sheet_is_open();
		if (origin_player) player_sheet_close(false);
		origin = lv_screen_active();
		switch_screen(screen);
	} else {
		lv_obj_t *dest = origin && lv_obj_is_valid(origin) && origin != screen ? origin : main_menu_screen;
		bool restore = origin_player;
		origin = NULL;
		origin_player = false;
		switch_screen_return_to(dest);
		if (restore) player_sheet_open(false);
	}
}
static void exit_cb(lv_event_t *e) { (void)e; carplayer_set_active(false); }
static bool back_guard(void) { carplayer_set_active(false); return true; }

void carplayer_init(gui_config_t *cfg) {
	if (screen) return;
	icon_init();
	stay_on = config_get_bool("car_mode", "stay_on", true);
	screen = lv_obj_create(NULL);
	lv_obj_remove_style_all(screen);
	lv_obj_set_style_bg_color(screen, lv_color_hex(bg), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(screen, false);
	int w = (int)cfg->screen_width, h = (int)cfg->screen_height;
	int top = cfg->top_bar_height + 12, m = 16, cw = w - m * 2;
	int body_h = h - top - 16;
	// At 360x640: 104 px artwork, 188 px tall transport targets with a 20 px
	// buffer above the Stay on row to avoid accidental toggles. The proportions
	// hold for the other Sonix panels and keep everything on one page.
	int art = cw < 300 ? 88 : 104;
	int info_y = top + 52, time_y = info_y + art + 20;
	int transport_y = time_y + 57;
	int transport_h = body_h - (transport_y - top) - 180;
	if (transport_h > 188) transport_h = 188;
	if (transport_h < 70) transport_h = 70;
	int mode_y = transport_y + transport_h + 12;
	int stay_y = mode_y + 58;

	label(screen, m, top + 4, cw - 108, 38, &font_ui_24_bold, ink, tr("car_mode"));
	lv_obj_t *exit = button(screen, w - m - 96, top, 96, 44, false, exit_cb);
	lv_obj_t *exit_text = label(exit, 4, 0, 88, 28, &font_ui_18, ink, tr("car_exit"));
	lv_obj_set_style_text_align(exit_text, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(exit_text);

	lv_obj_t *sleeve = plain(screen, m, info_y, art, art, card, 12);
	lv_obj_set_style_clip_corner(sleeve, true, 0);
	cover_note = glyph(sleeve, &icon_music_note, soft);
	cover_img = lv_image_create(sleeve);
	lv_obj_set_size(cover_img, art, art);
	lv_image_set_inner_align(cover_img, LV_IMAGE_ALIGN_CONTAIN);
	lv_obj_center(cover_img);
	lv_obj_set_hidden(cover_img, true);
	metadata_y = info_y + 2;
	metadata_width = cw - art - 14;
	title_label = label(screen, m + art + 14, metadata_y, metadata_width, 66,
						&font_ui_24_bold, ink, tr("quickpanel_no_track"));
	artist_label = label(screen, m + art + 14, info_y + 68, cw - art - 14, 34,
						 &font_ui_18, soft, "");

	progress = lv_bar_create(screen);
	lv_obj_remove_style_all(progress);
	lv_obj_set_pos(progress, m, time_y);
	lv_obj_set_size(progress, cw, 9);
	lv_obj_set_style_radius(progress, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(progress, lv_color_hex(card), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(progress, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_radius(progress, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(progress, lv_color_hex(accent), LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(progress, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_bar_set_range(progress, 0, 1000);
	elapsed_label = label(screen, m, time_y + 18, cw / 2, 28, &font_ui_18, soft, "--:--");
	duration_label = label(screen, m + cw / 2, time_y + 18, cw / 2, 28, &font_ui_18, soft, "");
	lv_obj_set_style_text_align(duration_label, LV_TEXT_ALIGN_RIGHT, 0);

	int gap = 8, side = (cw - 2 * gap) * 30 / 100, middle = cw - 2 * side - 2 * gap;
	prev_btn = button(screen, m, transport_y, side, transport_h, false, prev_cb);
	prev_img = glyph(prev_btn, &icon_skip_back_large, ink);
	play_btn = button(screen, m + side + gap, transport_y, middle, transport_h, true, play_cb);
	play_img = glyph(play_btn, &icon_play_large, bg);
	next_btn = button(screen, m + side + middle + 2 * gap, transport_y, side, transport_h, false, next_cb);
	next_img = glyph(next_btn, &icon_skip_forward_large, ink);

	mode_btn = button(screen, m, mode_y, cw, 48, false, mode_cb);
	mode_img = glyph(mode_btn, &icon_repeat_off, soft);
	lv_obj_align(mode_img, LV_ALIGN_LEFT_MID, 15, 0);
	mode_label = label(mode_btn, 58, 8, cw - 70, 32, &font_ui_20, ink, tr("car_mode_normal"));

	lv_obj_t *stay = plain(screen, m, stay_y, cw, 65, card, 14);
	label(stay, 13, 19, cw - 92, 32, &font_ui_20, ink, tr("car_stay_on"));
	stay_switch = lv_switch_create(stay);
	lv_obj_set_size(stay_switch, 56, 34);
	lv_obj_set_pos(stay_switch, cw - 69, 15);
	lv_obj_set_ext_click_area(stay_switch, 12);
	lv_obj_set_style_bg_color(stay_switch, lv_color_hex(0x50565e), LV_PART_MAIN);
	lv_obj_set_style_bg_color(stay_switch, lv_color_hex(accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
	lv_obj_set_style_bg_color(stay_switch, lv_color_hex(bg), LV_PART_KNOB | LV_STATE_CHECKED);
	lv_obj_set_state(stay_switch, LV_STATE_CHECKED, stay_on);
	lv_obj_add_event_cb(stay_switch, stay_changed, LV_EVENT_VALUE_CHANGED, NULL);
	bt_label = label(screen, m, stay_y + 76, cw, 30, &font_ui_18, soft, tr("car_bt_off"));
	lv_obj_set_style_text_align(bt_label, LV_TEXT_ALIGN_CENTER, 0);

	tick = lv_timer_create(poll_cb, 500, NULL);
	lv_timer_pause(tick);
	power_pause_in_standby(tick);
	lv_obj_add_event_cb(screen, loaded, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(screen, unloaded, LV_EVENT_SCREEN_UNLOAD_START, NULL);
	switcher_set_back_guard(screen, back_guard);
}

#ifdef HOST_BUILD
#include <assert.h>
void carplayer_test_stay(void) {
	assert(carplayer_is_active());
	lv_obj_update_layout(screen);
	assert(lv_obj_get_y(title_label) == metadata_y);
	assert(lv_obj_get_y(artist_label) == metadata_y + 36 ||
	       lv_obj_get_y(artist_label) == metadata_y + 66);
	assert(power_test_car_hold() == stay_on);
	bool initial = stay_on;
	lv_obj_set_state(stay_switch, LV_STATE_CHECKED, false);
	lv_obj_send_event(stay_switch, LV_EVENT_VALUE_CHANGED, NULL);
	assert(!power_test_car_hold());
	assert(!config_get_bool("car_mode", "stay_on", true));
	lv_obj_set_state(stay_switch, LV_STATE_CHECKED, true);
	lv_obj_send_event(stay_switch, LV_EVENT_VALUE_CHANGED, NULL);
	assert(power_test_car_hold());
	assert(config_get_bool("car_mode", "stay_on", false));
	lv_obj_set_state(stay_switch, LV_STATE_CHECKED, initial);
	lv_obj_send_event(stay_switch, LV_EVENT_VALUE_CHANGED, NULL);
	// Exercise stale geometry even when the screen is loaded before layout.
	metadata_valid=false;
	update_metadata("Short","Artist");
	lv_obj_update_layout(screen);
	assert(lv_obj_get_y(artist_label)==metadata_y+36);
	metadata_valid=false;
	update_metadata("A very long title that requires two lines on this screen","Artist");
	lv_obj_update_layout(screen);
	assert(lv_obj_get_y(artist_label)==metadata_y+66);
	metadata_valid=false;
	update_metadata("Short","");
	lv_obj_update_layout(screen);
	assert(lv_obj_get_y(artist_label)==metadata_y+36 && lv_label_get_text(artist_label)[0]==0);
	metadata_valid=false;
	refresh();
	playback_mode_t previous=playlist_get_mode();
	playlist_set_mode(PLAYBACK_MODE_NORMAL);
	refresh_mode(true);
	playback_mode_t order[]={PLAYBACK_MODE_STOP_AFTER,PLAYBACK_MODE_REPEAT_ALL,PLAYBACK_MODE_REPEAT_ONE,PLAYBACK_MODE_SHUFFLE,PLAYBACK_MODE_SHUFFLE_REPEAT,PLAYBACK_MODE_NORMAL};
	for(unsigned i=0;i<sizeof(order)/sizeof(order[0]);++i){
		lv_obj_send_event(mode_btn,LV_EVENT_CLICKED,NULL);
		assert(playlist_get_mode()==order[i] && config_get_int("player","playback_mode",-1)==order[i]);
	}
	playlist_set_mode(previous);player_mode_changed();refresh_mode(true);
	fprintf(stderr,"CARTEST: first-entry metadata layout, empty artist and six playback modes OK\n");
	fprintf(stderr, "CARTEST: stay toggle, persistence and independent power hold OK\n");
}
#endif

#ifdef HOST_BUILD
static const char *transport_tracks[3];
static uint32_t transport_start;
static int transport_stage;
static void transport_test_tick(lv_timer_t *t) {
	device_state_t st;device_state_get(&st);
	if(lv_tick_elaps(transport_start)>18000){fprintf(stderr,"CARTEST: timed out stage %d, %s %.3f status=%d\n",transport_stage,st.current_file,st.progress_current_secs,st.status);abort();}
	bool music=st.status==AUDIO_STATUS_PLAYING && st.progress_current_secs>0.12;
	switch(transport_stage) {
	case 0:
		if(music&&!strcmp(st.current_file,transport_tracks[0])){lv_obj_send_event(next_btn,LV_EVENT_CLICKED,NULL);transport_stage++;}
		break;
	case 1:
		if(music&&!strcmp(st.current_file,transport_tracks[1])){lv_obj_send_event(play_btn,LV_EVENT_CLICKED,NULL);transport_stage++;}
		break;
	case 2:
		if(st.status==AUDIO_STATUS_PAUSED){lv_obj_send_event(play_btn,LV_EVENT_CLICKED,NULL);transport_stage++;}
		break;
	case 3:
		if(music&&!strcmp(st.current_file,transport_tracks[1])){lv_obj_send_event(prev_btn,LV_EVENT_CLICKED,NULL);transport_stage++;}
		break;
	case 4:
		if(music&&!strcmp(st.current_file,transport_tracks[0])){
			lv_obj_send_event(next_btn,LV_EVENT_CLICKED,NULL);lv_obj_send_event(next_btn,LV_EVENT_CLICKED,NULL);transport_stage++;
		}
		break;
	case 5:
		if(music&&!strcmp(st.current_file,transport_tracks[2])){
			lv_timer_delete(t);audio_stop();carplayer_set_active(false);
			fprintf(stderr,"CARTEST: actual track Next, pause/resume, Prev and rapid skip OK\n");
		}
		break;
	}
}
void carplayer_test_transport(const char *a,const char *b,const char *c) {
	assert(a&&b&&c);
	transport_tracks[0]=a;transport_tracks[1]=b;transport_tracks[2]=c;
	playlist_set_mode(PLAYBACK_MODE_NORMAL);
	device_state_play_list(transport_tracks,3,0);
	carplayer_set_active(true);
	transport_stage=0;transport_start=lv_tick_get();
	lv_timer_create(transport_test_tick,50,NULL);
}
#endif
