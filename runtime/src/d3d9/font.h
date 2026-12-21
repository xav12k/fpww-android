/* Text for our own overlays (the achievement toast): a small TrueType rasterizer, and a built-in 5x7 bitmap font.
 *
 * What it is for: the toast is drawn on the CPU into a small picture; the text uses Poppins (SIL OFL, shipped in
 * runtime/assets/fonts, the font of the Station-Z visual guide), else the built-in bitmap font (ASCII; accented
 * letters drawn without their accent). Pictures are premultiplied BGRA (see-through cards).
 * What it does not do: hinting, kerning, scaled composite parts, right-to-left or complex scripts.
 */
#ifndef USF_FONT_H
#define USF_FONT_H

#include <stdint.h>

typedef struct Font Font;
Font *font_load(const char *path);            /* NULL when the file is missing or not a TrueType font we read */
/* draws UTF-8 `s` with its baseline at (x, y), `px` pixels to the em, colour 0xAARRGGBB blended premultiplied into
 * a premultiplied BGRA picture (`img` w x h, 4 bytes per pixel, rows of w); img NULL only measures. f NULL = the
 * built-in font. Returns the advance (pixels). font_draw_ex adds `track` pixels after every letter. */
int font_draw(const Font *f, const char *s, float px, uint8_t *img, int w, int h, float x, int y, uint32_t argb);
int font_draw_ex(const Font *f, const char *s, float px, float track, uint8_t *img, int w, int h, float x, int y,
                 uint32_t argb);
void font_vmetrics(const Font *f, float *ascent, float *descent);   /* hhea's, in ems (descent positive) */
void font_blend(uint8_t *px, float a, uint32_t argb);              /* one premultiplied pixel, colour at coverage a */
uint32_t utf8_next(const char **s);            /* one code point (0 at the end; bad bytes as U+FFFD) */

#endif
