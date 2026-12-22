/* What the Direct3D 9 bridge's files share besides dxvk_bridge.h: frame and draw counters, format sizes. */
#ifndef USF_D3D9_H
#define USF_D3D9_H

#include <stdint.h>

#include "../hle.h"

extern uint32_t g_frames;                               /* frames presented (hle_xinput.c) */
typedef struct { uint32_t draws; } DevState;
extern DevState g_dev;
uint32_t d3d_format_bpp(uint32_t fmt);                  /* bits per pixel (formats that are not block-compressed) */

#endif
