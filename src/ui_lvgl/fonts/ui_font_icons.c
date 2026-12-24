// Material Design Icons (heat-wave), Apache-2.0, pictogrammers.com. Generated with lv_font_conv; do not edit.
#ifdef LV_CONF_INCLUDE_SIMPLE   // LVGL boards only
/*******************************************************************************
 * Size: 18 px
 * Bpp: 4
 * Opts: --bpp 4 --size 18 --no-compress --font ../mdi/package/fonts/materialdesignicons-webfont.woff -r 0xF1A45 --format lvgl --lv-font-name ui_font_icons -o ui_font_icons.c
 ******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef UI_FONT_ICONS
#define UI_FONT_ICONS 1
#endif

#if UI_FONT_ICONS

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyphs*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {
    /* U+F1A45 "󱩅" */
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x4c, 0x10, 0xb, 0xa0, 0x0, 0xd6, 0x0, 0xec,
    0x0, 0x5f, 0x70, 0x9, 0xf3, 0x9, 0xf3, 0x0,
    0xed, 0x0, 0x3f, 0x90, 0x3f, 0x90, 0x8, 0xf3,
    0x0, 0xce, 0x0, 0x9f, 0x30, 0xe, 0xd0, 0x3,
    0xf9, 0x0, 0x1f, 0xb0, 0x6, 0xf6, 0x0, 0xaf,
    0x20, 0x7, 0xf4, 0x0, 0xce, 0x10, 0x1f, 0xb0,
    0x0, 0xdd, 0x0, 0x2f, 0xa0, 0x6, 0xf5, 0x0,
    0x9f, 0x30, 0x1e, 0xc0, 0x4, 0xf8, 0x1, 0xfa,
    0x0, 0x8f, 0x40, 0xc, 0xe0, 0xa, 0xf2, 0x1,
    0xfa, 0x0, 0x5f, 0x60, 0x3f, 0x80, 0x9, 0xf2,
    0x0, 0xdd, 0x0, 0x6, 0x0, 0x0, 0x30, 0x0,
    0x12, 0x0
};


/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {
    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,
    {.bitmap_index = 0, .adv_w = 288, .box_w = 14, .box_h = 14, .ofs_x = 2, .ofs_y = 0}
};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/



/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{
    {
        .range_start = 989765, .range_length = 1, .glyph_id_start = 1,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }
};



/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static  lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {
#else
static lv_font_fmt_txt_dsc_t font_dsc = {
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 4,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif
};



/*-----------------
 *  PUBLIC FONT
 *----------------*/

/*Initialize a public general font descriptor*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t ui_font_icons = {
#else
lv_font_t ui_font_icons = {
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 14,          /*The maximum line height required by the font*/
    .base_line = 0,             /*Baseline measured from the bottom of the line*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = 0,
    .underline_thickness = 0,
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,
#endif
    .user_data = NULL,
};



#endif /*#if UI_FONT_ICONS*/

#endif  // LV_CONF_INCLUDE_SIMPLE
