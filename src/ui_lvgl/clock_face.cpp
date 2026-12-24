#include "config.h"
#if HAS_UI_LVGL

#include "clock_face.h"
#include <initializer_list>
#include <stdio.h>
#include <string.h>

static void blink(lv_timer_t* t) {
  lv_obj_t* colon = (lv_obj_t*)lv_timer_get_user_data(t);
  if (lv_obj_get_screen(colon) != lv_screen_active()) return;
  const lv_opa_t opa = lv_tick_get() / 500 % 2 ? LV_OPA_TRANSP : LV_OPA_COVER;
  if (lv_obj_get_style_text_opa(colon, LV_PART_MAIN) != opa) lv_obj_set_style_text_opa(colon, opa, 0);
}

void clockFaceCreate(ClockFace& f, lv_obj_t* parent, const lv_font_t* font) {
  f.row = lv_obj_create(parent);
  lv_obj_remove_style_all(f.row);
  lv_obj_remove_flag(f.row, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_size(f.row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(f.row, LV_FLEX_FLOW_ROW);
  for (lv_obj_t** l : {&f.hours, &f.colon, &f.minutes}) {
    *l = lv_label_create(f.row);
    lv_obj_set_style_text_font(*l, font, 0);
    lv_label_set_text(*l, "");
  }
  lv_label_set_text(f.colon, ":");
  // Middle of the colon's ink up to the middle of the digits'.
  lv_font_glyph_dsc_t zero = {}, dots = {};
  if (lv_font_get_glyph_dsc(font, &zero, '0', 0) && lv_font_get_glyph_dsc(font, &dots, ':', 0))
    lv_obj_set_style_translate_y(f.colon, (dots.ofs_y + dots.box_h / 2) - (zero.ofs_y + zero.box_h / 2), 0);
  lv_timer_create(blink, 100, f.colon);
}

void clockFaceSet(ClockFace& f, const char* time, uint32_t color) {
  const char* sep = strchr(time, ':');
  if (lv_obj_has_flag(f.row, LV_OBJ_FLAG_HIDDEN) == (sep != nullptr)) {
    if (sep) lv_obj_remove_flag(f.row, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(f.row, LV_OBJ_FLAG_HIDDEN);
  }
  if (!sep) return;
  char h[4];
  snprintf(h, sizeof(h), "%.*s", (int)(sep - time), time);
  if (strcmp(lv_label_get_text(f.hours), h)) lv_label_set_text(f.hours, h);
  if (strcmp(lv_label_get_text(f.minutes), sep + 1)) lv_label_set_text(f.minutes, sep + 1);
  const lv_color_t c = lv_color_hex(color);
  if (lv_color_eq(lv_obj_get_style_text_color(f.hours, LV_PART_MAIN), c)) return;
  for (lv_obj_t* l : {f.hours, f.colon, f.minutes}) lv_obj_set_style_text_color(l, c, 0);
}

#endif  // HAS_UI_LVGL
