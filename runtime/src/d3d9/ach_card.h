/* The achievement toast's card, drawn on the CPU (ach_card.c, ach_icons.c) and put on screen by ach_toast.c.
 *
 * What it is for: the look of the Station-Z visual guide (GUIA-VISUAL-CONQUISTAS.md): one picture per toast,
 * premultiplied BGRA, holding three pieces the GPU draws separately because they move on their own: the card with
 * its shadow and texts (fades and slides), the icon with its ring (the "pop"), the time bar (shrinks).
 */
#ifndef USF_ACH_CARD_H
#define USF_ACH_CARD_H

#include <stdint.h>

enum { ICON_TROPHY, ICON_CLOUD, ICON_PHONE };
enum { FOOT_NONE, FOOT_CLOUD, FOOT_LOCAL };          /* USF_ACH_FOOTER=none|cloud|local (Station-Z's footerMode) */
enum { LANG_PT, LANG_EN, LANG_ES };

typedef struct {
    int compact;                /* "+N achievements unlocked" (n) instead of one achievement */
    int gold;                   /* the one that completes 100% */
    int footer, lang, n;
    char title[192], desc[512];
    char icon[1400];            /* the pack's decoded icon (<data>/achievements/icons/<sha1>.ppm), "" = the trophy */
} CardSpec;

typedef struct {
    uint8_t *px;                /* the picture, w x h, premultiplied BGRA */
    int w, h;
    int cw, ch;                 /* the card's size (screen pixels) */
    int rw, rh, mx, my;         /* region 1 at (0, 0): rw x rh, the card (with shadow) whose top-left is at (mx, my) */
    int iy, isz;                /* region 2 at (0, iy): the icon with its ring, isz square */
    float icx, icy;             /* where the icon's centre sits in the card */
    int by, bh;                 /* region 3 at (0, by): the time bar, cw x bh, drawn at the card's bottom */
} CardPic;

int ach_card_render(const CardSpec *c, float s, CardPic *out);   /* s = screen height / 720; 0 on failure */
void ach_card_free(CardPic *p);
void ach_icon_draw(int which, uint8_t *img, int w, int h, float x, float y, float size, uint32_t argb);   /* ach_icons.c */

#endif
