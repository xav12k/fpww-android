/* user32: windows, messages, monitors, display modes, keyboard state. The game's window is an SDL3 window.
 *
 * What it does: windows are entries of a table (Unity makes a main window and some hidden ones for device changes and
 * raw input); each thread has its own messages; SDL events (focus, size, keys, mouse, quit) become the messages
 * Windows would send; SendMessage and DispatchMessage call the window procedure (guest code).
 * What it does not do: draw anything itself, dialogs (Unity's resolution dialog is answered "Play!"), child controls.
 */
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "hle.h"
#include "thread.h"

#define DESKTOP 0x00010000u
#define HMON 0x00020001u
typedef struct {
    int used, visible, main, enabled;
    uint32_t proc, style, ex, user, parent, id, inst, tid, extra[16];
    int x, y, w, h, cls;
    char title[256];
} Win;
static Win wins[64];                                          /* 0 is the desktop */
typedef struct { char name[128]; uint32_t proc, style, icon, cursor; int used; } Cls;
static Cls classes[128];
SDL_Window *g_window;
static uint32_t g_main, g_focus, g_capture, g_cursor;
static int cursor_count;
static uint8_t keys[256];
static int mouse_x, mouse_y;

typedef struct { uint32_t hwnd, msg, wp, lp, tid, time; } Msg;
static Msg queue[1024];
static int nqueue;
static uint32_t quit_tid, quit_code, last_time;
static pthread_mutex_t qlock = PTHREAD_MUTEX_INITIALIZER;
typedef struct { uint32_t hwnd, id, ms, proc, tid; uint64_t due; } Timer;
static Timer timers[32];

static uint32_t cur_tid(void) { Thread *t = thread_self(); return t ? t->tid : 0; }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static Win *win_of(uint32_t h) { uint32_t i = (h - DESKTOP) / 4u; return h >= DESKTOP && !(h & 3u) && i < 64 && wins[i].used ? &wins[i] : NULL; }
static uint32_t hwnd_of(const Win *w) { return DESKTOP + 4u * (uint32_t)(w - wins); }

/* ---- SDL ---- */
static int video_ready;
static void sdl_init(void) {
    if (video_ready) return;
    if (g_headless) setenv("SDL_VIDEO_DRIVER", "dummy", 0);
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");   /* phones: landscape only */
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) hle_fatal("SDL_Init: %s", SDL_GetError());
    video_ready = 1;
}
void usf_sdl_audio(void);
void usf_sdl_audio(void) { SDL_InitSubSystem(SDL_INIT_AUDIO); }

/* the screen the game sees: the phone's, landscape, or USF_SCREEN=WxH */
void usf_screen(uint32_t *w, uint32_t *h, uint32_t *hz);
void usf_screen(uint32_t *w, uint32_t *h, uint32_t *hz) {
    static uint32_t sw, sh, shz;
    if (!sw) {
        unsigned a = 1280, b = 720;
        const char *e = getenv("USF_SCREEN");
        shz = 60;
        if (!e || sscanf(e, "%ux%u", &a, &b) != 2) {
            sdl_init();
            const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
            if (m && m->w > 0 && m->h > 0 && !g_headless) {
                a = (unsigned)(m->w > m->h ? m->w : m->h); b = (unsigned)(m->w > m->h ? m->h : m->w);
            }
        }
        sh = b; sw = a;
    }
    *w = sw; *h = sh; *hz = shz;
}
static uint32_t scr_w(void) { uint32_t w, h, z; usf_screen(&w, &h, &z); return w; }
static uint32_t scr_h(void) { uint32_t w, h, z; usf_screen(&w, &h, &z); return h; }

/* ---- messages ---- */
static void post_tid(uint32_t tid, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    pthread_mutex_lock(&qlock);
    if (msg == 0x0200u) for (int i = 0; i < nqueue; i++)       /* only the newest WM_MOUSEMOVE matters */
        if (queue[i].msg == msg && queue[i].hwnd == hwnd) { queue[i].wp = wp; queue[i].lp = lp; pthread_mutex_unlock(&qlock); return; }
    if (nqueue < 1024) queue[nqueue++] = (Msg){hwnd, msg, wp, lp, tid, (uint32_t)now_ms()};
    pthread_mutex_unlock(&qlock);
}
static void post(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Win *w = win_of(hwnd);
    post_tid(w ? w->tid : cur_tid(), hwnd, msg, wp, lp);
}
static uint32_t send(CPU *c, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Win *w = win_of(hwnd);
    if (!w || !w->proc) return 0;
    return guest_call(c, w->proc, CONV_STDCALL, 4, hwnd, msg, wp, lp);
}

static uint32_t vk_of(SDL_Scancode s) {
    if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) return 'A' + (uint32_t)(s - SDL_SCANCODE_A);
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9) return '1' + (uint32_t)(s - SDL_SCANCODE_1);
    if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F12) return 0x70u + (uint32_t)(s - SDL_SCANCODE_F1);
    if (s >= SDL_SCANCODE_KP_1 && s <= SDL_SCANCODE_KP_9) return 0x61u + (uint32_t)(s - SDL_SCANCODE_KP_1);
    switch (s) {
    case SDL_SCANCODE_0: return '0'; case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return 0x0D;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_AC_BACK: return 0x1B; case SDL_SCANCODE_BACKSPACE: return 0x08;
    case SDL_SCANCODE_TAB: return 0x09; case SDL_SCANCODE_SPACE: return 0x20; case SDL_SCANCODE_LEFT: return 0x25;
    case SDL_SCANCODE_UP: return 0x26; case SDL_SCANCODE_RIGHT: return 0x27; case SDL_SCANCODE_DOWN: return 0x28;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return 0x10; case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return 0x11;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return 0x12; case SDL_SCANCODE_INSERT: return 0x2D;
    case SDL_SCANCODE_DELETE: return 0x2E; case SDL_SCANCODE_HOME: return 0x24; case SDL_SCANCODE_END: return 0x23;
    case SDL_SCANCODE_PAGEUP: return 0x21; case SDL_SCANCODE_PAGEDOWN: return 0x22; case SDL_SCANCODE_KP_0: return 0x60;
    case SDL_SCANCODE_KP_PERIOD: return 0x6E; case SDL_SCANCODE_KP_PLUS: return 0x6B; case SDL_SCANCODE_KP_MINUS: return 0x6D;
    case SDL_SCANCODE_KP_MULTIPLY: return 0x6A; case SDL_SCANCODE_KP_DIVIDE: return 0x6F; case SDL_SCANCODE_COMMA: return 0xBC;
    case SDL_SCANCODE_PERIOD: return 0xBE; case SDL_SCANCODE_SLASH: return 0xBF; case SDL_SCANCODE_SEMICOLON: return 0xBA;
    case SDL_SCANCODE_APOSTROPHE: return 0xDE; case SDL_SCANCODE_LEFTBRACKET: return 0xDB; case SDL_SCANCODE_RIGHTBRACKET: return 0xDD;
    case SDL_SCANCODE_BACKSLASH: return 0xDC; case SDL_SCANCODE_GRAVE: return 0xC0; case SDL_SCANCODE_MINUS: return 0xBD;
    case SDL_SCANCODE_EQUALS: return 0xBB; case SDL_SCANCODE_CAPSLOCK: return 0x14;
    default: return 0;
    }
}
/* set-1 scan codes by virtual key (0x100: extended) */
static uint32_t scan_of(uint32_t vk) {
    static const uint8_t let[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    if (vk >= 'A' && vk <= 'Z') return let[vk - 'A'];
    if (vk >= '1' && vk <= '9') return vk - '1' + 2;
    if (vk >= 0x70 && vk <= 0x79) return vk - 0x70 + 0x3B;
    if (vk >= 0x60 && vk <= 0x69) { static const uint8_t np[10] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49}; return np[vk - 0x60]; }
    switch (vk) {
    case '0': return 0x0B; case 0x7A: return 0x57; case 0x7B: return 0x58; case 0x0D: return 0x1C; case 0x1B: return 1; case 0x08: return 0x0E;
    case 0x09: return 0x0F; case 0x20: return 0x39; case 0x25: return 0x14B; case 0x26: return 0x148; case 0x27: return 0x14D; case 0x28: return 0x150;
    case 0x10: return 0x2A; case 0x11: return 0x1D; case 0x12: return 0x38; case 0x2D: return 0x152; case 0x2E: return 0x153; case 0x24: return 0x147;
    case 0x23: return 0x14F; case 0x21: return 0x149; case 0x22: return 0x151; case 0xBC: return 0x33; case 0xBE: return 0x34; case 0xBF: return 0x35;
    case 0xBA: return 0x27; case 0xDE: return 0x28; case 0xDB: return 0x1A; case 0xDD: return 0x1B; case 0xDC: return 0x2B; case 0xC0: return 0x29;
    case 0xBD: return 0x0C; case 0xBB: return 0x0D; case 0x14: return 0x3A; case 0x6A: return 0x37; case 0x6B: return 0x4E; case 0x6D: return 0x4A;
    case 0x6E: return 0x53; case 0x6F: return 0x135;
    default: return 0;
    }
}
void usf_key(uint32_t vk, int down);                          /* also called by the touch pad */
void usf_key(uint32_t vk, int down) {
    if (!vk || vk > 255 || !g_main) return;
    int was = keys[vk] & 0x80;
    keys[vk] = (uint8_t)((keys[vk] & 1) | (down ? 0x80 : 0));
    if (down && !was) keys[vk] ^= 1;
    uint32_t sc = scan_of(vk), lp = 1u | (sc & 0x1FFu) << 16 | (was ? 1u << 30 : 0) | (down ? 0 : 0xC0000000u);
    post(g_main, down ? 0x0100u : 0x0101u, vk, lp);
}

static void mouse(float fx, float fy) {                       /* window points -> the size the game gave its window */
    Win *w = win_of(g_main);
    int pw = 0, ph = 0;
    if (!w || !g_window) return;
    SDL_GetWindowSize(g_window, &pw, &ph);
    mouse_x = pw > 0 ? (int)(fx * (float)w->w / (float)pw) : (int)fx;
    mouse_y = ph > 0 ? (int)(fy * (float)w->h / (float)ph) : (int)fy;
}
static uint32_t mouse_lp(void) { return ((uint32_t)mouse_x & 0xFFFFu) | (uint32_t)mouse_y << 16; }
static uint32_t mk_state(void) { return (keys[1] & 0x80 ? 1u : 0) | (keys[2] & 0x80 ? 2u : 0) | (keys[4] & 0x80 ? 0x10u : 0) | (keys[0x10] & 0x80 ? 4u : 0) | (keys[0x11] & 0x80 ? 8u : 0); }

static void focus(uint32_t on) {
    post(g_main, 0x001Cu, on, 0);                             /* WM_ACTIVATEAPP */
    post(g_main, 0x0086u, on, 0);                             /* WM_NCACTIVATE */
    post(g_main, 0x0006u, on, 0);                             /* WM_ACTIVATE */
    post(g_main, on ? 0x0007u : 0x0008u, 0, 0);               /* WM_SETFOCUS, WM_KILLFOCUS */
    if (on) g_focus = g_main;
}
static void pump(void) {
    Win *mw = win_of(g_main);
    if (!video_ready || !mw || mw->tid != cur_tid()) return;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: post(g_main, 0x0010u, 0, 0); break;                /* WM_CLOSE */
        case SDL_EVENT_WINDOW_FOCUS_GAINED: focus(1); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: if (!getenv("USF_ALWAYS_FOCUS")) focus(0); break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: usf_key(vk_of(e.key.scancode), e.type == SDL_EVENT_KEY_DOWN); break;
        case SDL_EVENT_MOUSE_MOTION: mouse(e.motion.x, e.motion.y); post(g_main, 0x0200u, mk_state(), mouse_lp()); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
            int down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN, b = e.button.button;
            uint32_t vk = b == SDL_BUTTON_LEFT ? 1 : b == SDL_BUTTON_RIGHT ? 2 : b == SDL_BUTTON_MIDDLE ? 4 : 0;
            if (!vk) break;
            mouse(e.button.x, e.button.y);
            post(g_main, 0x0200u, mk_state(), mouse_lp());
            keys[vk] = down ? 0x80 : 0;
            post(g_main, (vk == 1 ? 0x0201u : vk == 2 ? 0x0204u : 0x0207u) + (down ? 0 : 1), mk_state(), mouse_lp());
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL: post(g_main, 0x020Au, (uint32_t)(int32_t)(e.wheel.y * 120.0f) << 16 | mk_state(), mouse_lp()); break;
        }
    }
}
static void due_timers(void) {
    uint64_t t = now_ms();
    uint32_t me = cur_tid();
    for (int i = 0; i < 32; i++)
        if (timers[i].ms && timers[i].tid == me && t >= timers[i].due) {
            timers[i].due = t + timers[i].ms;
            post_tid(me, timers[i].hwnd, 0x0113u, timers[i].id, timers[i].proc);                  /* WM_TIMER */
        }
}

static int take(uint32_t p, uint32_t hwnd, uint32_t lo, uint32_t hi, int remove) {
    uint32_t me = cur_tid();
    pump();
    due_timers();
    pthread_mutex_lock(&qlock);
    for (int i = 0; i < nqueue; i++) {
        Msg m = queue[i];
        if (m.tid != me || (hwnd && hwnd != 0xFFFFFFFFu && m.hwnd != hwnd) || (hwnd == 0xFFFFFFFFu && m.hwnd)) continue;
        if ((lo || hi) && (m.msg < lo || m.msg > hi)) continue;
        if (remove) { nqueue--; memmove(queue + i, queue + i + 1, (size_t)(nqueue - i) * sizeof queue[0]); }
        pthread_mutex_unlock(&qlock);
        last_time = m.time;
        W32(p, m.hwnd); W32(p + 4, m.msg); W32(p + 8, m.wp); W32(p + 12, m.lp); W32(p + 16, m.time);
        W32(p + 20, (uint32_t)mouse_x); W32(p + 24, (uint32_t)mouse_y);
        return 1;
    }
    int quit = quit_tid == me && me;
    if (quit && remove) quit_tid = 0;
    pthread_mutex_unlock(&qlock);
    if (quit) { memset(HOST(p), 0, 28); W32(p + 4, 0x0012u); W32(p + 8, quit_code); }              /* WM_QUIT */
    return quit;
}
uint32_t u32_PeekMessageW(CPU *c, uint32_t a) { (void)c; return (uint32_t)take(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4) & 1u); }
uint32_t u32_PeekMessageA(CPU *c, uint32_t a) { return u32_PeekMessageW(c, a); }
uint32_t u32_GetMessageW(CPU *c, uint32_t a) {
    (void)c;
    while (!take(ARG(0), ARG(1), ARG(2), ARG(3), 1)) { struct timespec d = {0, 1000000}; nanosleep(&d, NULL); }
    return R32(ARG(0) + 4) != 0x0012u;
}
uint32_t u32_GetMessageA(CPU *c, uint32_t a) { return u32_GetMessageW(c, a); }
uint32_t u32_DispatchMessageW(CPU *c, uint32_t a) {
    uint32_t m = ARG(0), h = R32(m), msg = R32(m + 4);
    if (msg == 0x0113u && R32(m + 12)) return guest_call(c, R32(m + 12), CONV_STDCALL, 4, h, msg, R32(m + 8), (uint32_t)now_ms());
    return send(c, h, msg, R32(m + 8), R32(m + 12));
}
uint32_t u32_DispatchMessageA(CPU *c, uint32_t a) { return u32_DispatchMessageW(c, a); }
static uint32_t char_of(uint32_t vk) {
    int sh = (keys[0x10] & 0x80) != 0, caps = keys[0x14] & 1;
    if (vk >= 'A' && vk <= 'Z') return sh ^ caps ? vk : vk + 32;
    if (vk >= '0' && vk <= '9') return sh ? (uint32_t)")!@#$%^&*("[vk - '0'] : vk;
    if (vk >= 0x60 && vk <= 0x69) return vk - 0x60 + '0';
    switch (vk) {
    case 0x0D: return 13; case 0x08: return 8; case 0x09: return 9; case 0x1B: return 27; case 0x20: return ' ';
    case 0xBC: return sh ? '<' : ','; case 0xBE: return sh ? '>' : '.'; case 0xBF: return sh ? '?' : '/'; case 0xBA: return sh ? ':' : ';';
    case 0xDE: return sh ? '"' : '\''; case 0xDB: return sh ? '{' : '['; case 0xDD: return sh ? '}' : ']'; case 0xDC: return sh ? '|' : '\\';
    case 0xC0: return sh ? '~' : '`'; case 0xBD: return sh ? '_' : '-'; case 0xBB: return sh ? '+' : '='; case 0x6A: return '*';
    case 0x6B: return '+'; case 0x6D: return '-'; case 0x6E: return '.'; case 0x6F: return '/';
    default: return 0;
    }
}
uint32_t u32_TranslateMessage(CPU *c, uint32_t a) {
    uint32_t m = ARG(0), ch;
    (void)c;
    if (R32(m + 4) != 0x0100u || !(ch = char_of(R32(m + 8)))) return 0;
    post(R32(m), 0x0102u, ch, R32(m + 12));                   /* WM_CHAR */
    return 1;
}
uint32_t u32_PostMessageW(CPU *c, uint32_t a) { (void)c; if (ARG(0) && !win_of(ARG(0))) { set_last_error(c, 1400); return 0; } post(ARG(0), ARG(1), ARG(2), ARG(3)); return 1; }
uint32_t u32_PostMessageA(CPU *c, uint32_t a) { return u32_PostMessageW(c, a); }
uint32_t u32_PostThreadMessageW(CPU *c, uint32_t a) { (void)c; post_tid(ARG(0), 0, ARG(1), ARG(2), ARG(3)); return 1; }
uint32_t u32_PostQuitMessage(CPU *c, uint32_t a) { (void)c; quit_code = ARG(0); quit_tid = cur_tid(); return 0; }
uint32_t u32_SendMessageW(CPU *c, uint32_t a) { return send(c, ARG(0), ARG(1), ARG(2), ARG(3)); }
uint32_t u32_SendMessageA(CPU *c, uint32_t a) { return send(c, ARG(0), ARG(1), ARG(2), ARG(3)); }
uint32_t u32_SendMessageTimeoutW(CPU *c, uint32_t a) { uint32_t r = send(c, ARG(0), ARG(1), ARG(2), ARG(3)); if (ARG(6)) W32(ARG(6), r); return 1; }
uint32_t u32_SendMessageTimeoutA(CPU *c, uint32_t a) { return u32_SendMessageTimeoutW(c, a); }
uint32_t u32_GetQueueStatus(CPU *c, uint32_t a) { (void)c; (void)a; pump(); uint32_t me = cur_tid(), n = 0; pthread_mutex_lock(&qlock); for (int i = 0; i < nqueue; i++) n |= queue[i].tid == me; pthread_mutex_unlock(&qlock); return n ? 0x00FF00FFu : 0; }
uint32_t u32_GetMessageTime(CPU *c, uint32_t a) { (void)c; (void)a; return last_time; }
uint32_t u32_GetMessagePos(CPU *c, uint32_t a) { (void)c; (void)a; return mouse_lp(); }
uint32_t u32_GetMessageExtraInfo(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t u32_RegisterWindowMessageW(CPU *c, uint32_t a) { static uint32_t n = 0xC000; (void)c; (void)a; return n++; }
uint32_t u32_RegisterWindowMessageA(CPU *c, uint32_t a) { return u32_RegisterWindowMessageW(c, a); }
uint32_t u32_SetTimer(CPU *c, uint32_t a) {
    (void)c;
    int k = -1;
    for (int i = 0; i < 32; i++) if (timers[i].ms && timers[i].hwnd == ARG(0) && timers[i].id == ARG(1) && ARG(0)) k = i;
    for (int i = 0; i < 32 && k < 0; i++) if (!timers[i].ms) k = i;
    if (k < 0) return 0;
    uint32_t ms = ARG(2) < 10 ? 10 : ARG(2), id = ARG(0) ? ARG(1) : 0x7F00u + (uint32_t)k;
    timers[k] = (Timer){ARG(0), id, ms, ARG(3), cur_tid(), now_ms() + ms};
    return id ? id : 1;
}
uint32_t u32_KillTimer(CPU *c, uint32_t a) { (void)c; for (int i = 0; i < 32; i++) if (timers[i].ms && timers[i].hwnd == ARG(0) && timers[i].id == ARG(1)) { timers[i].ms = 0; return 1; } return 0; }

/* ---- window classes and windows ---- */
static void cls_name(uint32_t p, int wide, char *o, size_t n) { if (p < 0x10000u) snprintf(o, n, "#%u", p); else if (wide) w2utf8(p, o, n); else snprintf(o, n, "%s", STR(p)); }
static uint32_t reg_class(uint32_t name, uint32_t proc, uint32_t style, int wide) {
    for (int i = 1; i < 128; i++) if (!classes[i].used) {
        cls_name(name, wide, classes[i].name, 128);
        classes[i].proc = proc; classes[i].style = style; classes[i].used = 1;
        usf_log("RegisterClass(%s) procedure %08x\n", classes[i].name, proc);
        return 0xC000u + (uint32_t)i;
    }
    return 0;
}
uint32_t u32_RegisterClassW(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); return reg_class(R32(p + 36), R32(p + 4), R32(p), 1); }
uint32_t u32_RegisterClassExW(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); return reg_class(R32(p + 40), R32(p + 8), R32(p + 4), 1); }
static int find_class(uint32_t p, int wide) {
    char n[128];
    if (p >= 0xC001u && p < 0xC080u && classes[p - 0xC000u].used) return (int)(p - 0xC000u);
    cls_name(p, wide, n, sizeof n);
    for (int i = 1; i < 128; i++) if (classes[i].used && !strcasecmp(classes[i].name, n)) return i;
    return 0;
}
uint32_t u32_UnregisterClassW(CPU *c, uint32_t a) { (void)c; int k = find_class(ARG(0), 1); if (k) classes[k].used = 0; return k != 0; }

static uint32_t create_window(CPU *c, uint32_t a, int wide) {
    int k = find_class(ARG(1), wide);
    char cn[128];
    cls_name(ARG(1), wide, cn, sizeof cn);
    Win *w = NULL;
    for (int i = 1; i < 64; i++) if (!wins[i].used) { w = &wins[i]; break; }
    if (!w || !k) { usf_log("CreateWindow: no class %s\n", cn); set_last_error(c, 1407); return 0; }
    memset(w, 0, sizeof *w);
    w->used = w->enabled = 1;
    w->cls = k; w->proc = classes[k].proc; w->ex = ARG(0); w->style = ARG(3); w->parent = ARG(8); w->id = ARG(9); w->inst = ARG(10);
    w->tid = cur_tid();
    if (ARG(2)) { if (wide) w2utf8(ARG(2), w->title, sizeof w->title); else snprintf(w->title, sizeof w->title, "%s", STR(ARG(2))); }
    w->x = ARG(4) == 0x80000000u ? 0 : (int)ARG(4); w->y = ARG(5) == 0x80000000u ? 0 : (int)ARG(5);
    w->w = ARG(6) == 0x80000000u ? 640 : (int)ARG(6); w->h = ARG(7) == 0x80000000u ? 480 : (int)ARG(7);
    uint32_t h = hwnd_of(w);
    if (!g_main && !w->parent && strstr(cn, "UnityWndClass")) {
        sdl_init();
        w->main = 1;
        g_main = h;
#ifdef __ANDROID__
        g_window = SDL_CreateWindow(w->title, (int)scr_w(), (int)scr_h(), SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIDDEN);
#else
        /* no screen at all ("dummy"): no Vulkan either; "offscreen" (tests with a software GPU) draws without showing */
        const char *drv = SDL_GetCurrentVideoDriver();
        g_window = SDL_CreateWindow(w->title, w->w, w->h, (drv && !strcmp(drv, "dummy") ? 0 : SDL_WINDOW_VULKAN) | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
#endif
        if (!g_window) hle_fatal("SDL_CreateWindow: %s", SDL_GetError());
    }
    fprintf(stderr, "usf: window %x class '%s' title '%s' %dx%d style %08x%s\n", h, cn, w->title, w->w, w->h, w->style, w->main ? " (the game's)" : "");
    uint32_t cs = gcalloc(48);                                /* CREATESTRUCT */
    W32(cs, ARG(11)); W32(cs + 4, ARG(10)); W32(cs + 8, ARG(9)); W32(cs + 12, ARG(8)); W32(cs + 16, (uint32_t)w->h);
    W32(cs + 20, (uint32_t)w->w); W32(cs + 24, (uint32_t)w->y); W32(cs + 28, (uint32_t)w->x); W32(cs + 32, w->style);
    W32(cs + 36, ARG(2)); W32(cs + 40, ARG(1)); W32(cs + 44, w->ex);
    uint32_t ok = send(c, h, 0x0081u, 0, cs);                 /* WM_NCCREATE */
    if (ok && send(c, h, 0x0001u, 0, cs) == 0xFFFFFFFFu) ok = 0;                                  /* WM_CREATE */
    gfree(cs);
    if (!ok) { w->used = 0; if (g_main == h) g_main = 0; return 0; }
    if (!(w->style & 0x40000000u) && w->w > 0) send(c, h, 0x0005u, 0, (uint32_t)w->w | (uint32_t)w->h << 16);   /* WM_SIZE */
    if (w->style & 0x10000000u) { extern uint32_t u32_ShowWindow(CPU *, uint32_t); uint32_t t = gmalloc(8); W32(t, h); W32(t + 4, 5); u32_ShowWindow(c, t); gfree(t); }
    return h;
}
uint32_t u32_CreateWindowExW(CPU *c, uint32_t a) { return create_window(c, a, 1); }
uint32_t u32_CreateWindowExA(CPU *c, uint32_t a) { return create_window(c, a, 0); }
uint32_t u32_ShowWindow(CPU *c, uint32_t a) {
    uint32_t h = ARG(0), cmd = ARG(1);
    Win *w = win_of(h);
    if (!w) return 0;
    int was = w->visible;
    w->visible = cmd != 0;
    if (w->visible) w->style |= 0x10000000u; else w->style &= ~0x10000000u;
    if (was != w->visible) send(c, h, 0x0018u, (uint32_t)w->visible, 0);                          /* WM_SHOWWINDOW */
    if (w->main && g_window && w->visible && !was) {
        if (!g_headless) SDL_ShowWindow(g_window);
        g_focus = h;
        send(c, h, 0x001Cu, 1, 0); send(c, h, 0x0086u, 1, 0); send(c, h, 0x0006u, 1, 0); send(c, h, 0x0007u, 0, 0);
        send(c, h, 0x0005u, 0, (uint32_t)w->w | (uint32_t)w->h << 16);
    }
    return (uint32_t)was;
}
uint32_t u32_DestroyWindow(CPU *c, uint32_t a) {
    uint32_t h = ARG(0);
    Win *w = win_of(h);
    if (!w || w == wins) return 0;
    send(c, h, 0x0002u, 0, 0);                                /* WM_DESTROY */
    send(c, h, 0x0082u, 0, 0);                                /* WM_NCDESTROY */
    w->used = 0;
    if (w->main) { g_main = 0; if (g_window) SDL_DestroyWindow(g_window); g_window = NULL; }
    if (g_focus == h) g_focus = 0;
    return 1;
}
static void resize(CPU *c, Win *w, int x, int y, int cx, int cy, uint32_t fl) {
    uint32_t h = hwnd_of(w);
    int moved = !(fl & 2u) && (x != w->x || y != w->y), sized = !(fl & 1u) && (cx != w->w || cy != w->h);
    if (moved) { w->x = x; w->y = y; }
    if (sized) {
        w->w = cx; w->h = cy;
#ifndef __ANDROID__
        if (w->main && g_window) SDL_SetWindowSize(g_window, cx, cy);
#endif
    }
    if (moved) send(c, h, 0x0003u, 0, ((uint32_t)w->x & 0xFFFFu) | (uint32_t)w->y << 16);         /* WM_MOVE */
    if (sized) send(c, h, 0x0005u, 0, (uint32_t)w->w | (uint32_t)w->h << 16);                     /* WM_SIZE */
}
uint32_t u32_SetWindowPos(CPU *c, uint32_t a) {
    Win *w = win_of(ARG(0));
    if (!w) return 0;
    uint32_t fl = ARG(6);
    resize(c, w, (int)ARG(2), (int)ARG(3), (int)ARG(4), (int)ARG(5), fl);
    if (fl & 0x40u) { uint32_t t = gmalloc(8); W32(t, hwnd_of(w)); W32(t + 4, 5); u32_ShowWindow(c, t); gfree(t); }
    return 1;
}

uint32_t u32_DefWindowProcW(CPU *c, uint32_t a) {
    uint32_t h = ARG(0);
    Win *w = win_of(h);
    switch (ARG(1)) {
    case 0x0010u: u32_DestroyWindow(c, a); return 0;           /* WM_CLOSE */
    case 0x0081u: return 1;                                    /* WM_NCCREATE */
    case 0x0086u: return 1;                                    /* WM_NCACTIVATE */
    case 0x0014u: return 1;                                    /* WM_ERASEBKGND */
    case 0x0084u: return 1;                                    /* WM_NCHITTEST: HTCLIENT */
    case 0x000Eu: return w ? (uint32_t)strlen(w->title) : 0;   /* WM_GETTEXTLENGTH */
    case 0x0104u: return 0;                                    /* WM_SYSKEYDOWN */
    default: return 0;
    }
}
uint32_t u32_DefWindowProcA(CPU *c, uint32_t a) { return u32_DefWindowProcW(c, a); }

uint32_t u32_GetWindowLongW(CPU *c, uint32_t a) {
    Win *w = win_of(ARG(0));
    int32_t i = (int32_t)ARG(1);
    if (!w) { set_last_error(c, 1400); return 0; }
    switch (i) {
    case -4: return w->proc; case -6: return w->inst; case -8: return w->parent; case -12: return w->id;
    case -16: return w->style; case -20: return w->ex; case -21: return w->user;
    default: return i >= 0 && i < 64 ? w->extra[i / 4] : 0;
    }
}
uint32_t u32_SetWindowLongW(CPU *c, uint32_t a) {
    Win *w = win_of(ARG(0));
    int32_t i = (int32_t)ARG(1);
    uint32_t old = u32_GetWindowLongW(c, a), v = ARG(2);
    if (!w) return 0;
    set_last_error(c, 0);
    switch (i) {
    case -4: w->proc = v; break; case -6: w->inst = v; break; case -8: w->parent = v; break; case -12: w->id = v; break;
    case -16: w->style = v; break; case -20: w->ex = v; break; case -21: w->user = v; break;
    default: if (i >= 0 && i < 64) w->extra[i / 4] = v;
    }
    return old;
}
uint32_t u32_GetWindowLongA(CPU *c, uint32_t a) { return u32_GetWindowLongW(c, a); }
uint32_t u32_SetWindowLongA(CPU *c, uint32_t a) { return u32_SetWindowLongW(c, a); }
uint32_t u32_SetWindowTextW(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (w && ARG(1)) { w2utf8(ARG(1), w->title, sizeof w->title); if (w->main && g_window) SDL_SetWindowTitle(g_window, w->title); } return w != NULL; }
uint32_t u32_SetWindowTextA(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (w && ARG(1)) snprintf(w->title, sizeof w->title, "%s", STR(ARG(1))); return w != NULL; }
uint32_t u32_GetWindowTextW(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (!w || !ARG(2)) return 0; utf8_to_w(w->title, ARG(1), ARG(2)); return (uint32_t)wlen(ARG(1)); }
uint32_t u32_IsWindow(CPU *c, uint32_t a) { (void)c; return win_of(ARG(0)) != NULL; }
uint32_t u32_IsWindowVisible(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); return w && w->visible; }
uint32_t u32_IsIconic(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t u32_EnableWindow(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (!w) return 0; int was = w->enabled; w->enabled = ARG(1) != 0; return !was; }
uint32_t u32_GetParent(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); return w ? w->parent : 0; }
uint32_t u32_GetAncestor(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); return !w ? 0 : ARG(1) == 1 ? (w->parent ? w->parent : DESKTOP) : ARG(0); }
uint32_t u32_FindWindowW(CPU *c, uint32_t a) {
    char t[256] = "";
    (void)c;
    int k = ARG(0) ? find_class(ARG(0), 1) : -1;
    if (ARG(1)) w2utf8(ARG(1), t, sizeof t);
    for (int i = 1; i < 64; i++) if (wins[i].used && (k < 0 || wins[i].cls == k) && (!ARG(1) || !strcmp(wins[i].title, t))) return hwnd_of(&wins[i]);
    return 0;
}
uint32_t u32_EnumWindows(CPU *c, uint32_t a) {
    for (int i = 1; i < 64; i++) if (wins[i].used && !wins[i].parent && !guest_call(c, ARG(0), CONV_STDCALL, 2, hwnd_of(&wins[i]), ARG(1))) return 0;
    return 1;
}
uint32_t u32_GetWindowThreadProcessId(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (ARG(1)) W32(ARG(1), 0x1000u); return w ? w->tid : 0; }
uint32_t u32_GetForegroundWindow(CPU *c, uint32_t a) { (void)c; (void)a; return g_main ? g_main : DESKTOP; }
uint32_t u32_GetActiveWindow(CPU *c, uint32_t a) { (void)c; (void)a; return g_main; }
uint32_t u32_GetFocus(CPU *c, uint32_t a) { (void)c; (void)a; return g_focus; }
uint32_t u32_SetFocus(CPU *c, uint32_t a) { uint32_t old = g_focus; if (ARG(0) != old && win_of(ARG(0))) { g_focus = ARG(0); if (old) send(c, old, 0x0008u, g_focus, 0); send(c, g_focus, 0x0007u, old, 0); } return old; }
uint32_t u32_SetForegroundWindow(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_GetDesktopWindow(CPU *c, uint32_t a) { (void)c; (void)a; return DESKTOP; }
uint32_t u32_WindowFromPoint(CPU *c, uint32_t a) { (void)c; (void)a; return g_main; }
uint32_t u32_SetCapture(CPU *c, uint32_t a) { (void)c; uint32_t o = g_capture; g_capture = ARG(0); return o; }
uint32_t u32_ReleaseCapture(CPU *c, uint32_t a) { (void)c; (void)a; g_capture = 0; return 1; }
uint32_t u32_UpdateWindow(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_ValidateRect(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_WaitForInputIdle(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }

/* ---- rectangles ---- */
static void rect(uint32_t p, int l, int t, int r, int b) { W32(p, (uint32_t)l); W32(p + 4, (uint32_t)t); W32(p + 8, (uint32_t)r); W32(p + 12, (uint32_t)b); }
uint32_t u32_GetClientRect(CPU *c, uint32_t a) {
    Win *w = win_of(ARG(0));
    if (ARG(0) == DESKTOP) { rect(ARG(1), 0, 0, (int)scr_w(), (int)scr_h()); return 1; }
    if (!w) { set_last_error(c, 1400); return 0; }
    rect(ARG(1), 0, 0, w->w, w->h);
    return 1;
}
uint32_t u32_GetWindowRect(CPU *c, uint32_t a) {
    Win *w = win_of(ARG(0));
    if (ARG(0) == DESKTOP) { rect(ARG(1), 0, 0, (int)scr_w(), (int)scr_h()); return 1; }
    if (!w) { set_last_error(c, 1400); return 0; }
    rect(ARG(1), w->x, w->y, w->x + w->w, w->y + w->h);
    return 1;
}
uint32_t u32_AdjustWindowRect(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }                 /* no borders */
uint32_t u32_AdjustWindowRectEx(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_ClientToScreen(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (w) { W32(ARG(1), R32(ARG(1)) + (uint32_t)w->x); W32(ARG(1) + 4, R32(ARG(1) + 4) + (uint32_t)w->y); } return w != NULL; }
uint32_t u32_ScreenToClient(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); if (w) { W32(ARG(1), R32(ARG(1)) - (uint32_t)w->x); W32(ARG(1) + 4, R32(ARG(1) + 4) - (uint32_t)w->y); } return w != NULL; }
uint32_t u32_SetRect(CPU *c, uint32_t a) { (void)c; rect(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4)); return 1; }
uint32_t u32_CopyRect(CPU *c, uint32_t a) { (void)c; memmove(HOST(ARG(0)), HOST(ARG(1)), 16); return 1; }
uint32_t u32_OffsetRect(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); rect(p, (int)(R32(p) + ARG(1)), (int)(R32(p + 4) + ARG(2)), (int)(R32(p + 8) + ARG(1)), (int)(R32(p + 12) + ARG(2))); return 1; }
uint32_t u32_EqualRect(CPU *c, uint32_t a) { (void)c; return !memcmp(HOST(ARG(0)), HOST(ARG(1)), 16); }
uint32_t u32_PtInRect(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); int x = (int)ARG(1), y = (int)ARG(2); return x >= (int)R32(p) && x < (int)R32(p + 8) && y >= (int)R32(p + 4) && y < (int)R32(p + 12); }
uint32_t u32_GetWindowPlacement(CPU *c, uint32_t a) { (void)c; Win *w = win_of(ARG(0)); uint32_t p = ARG(1); if (!w) return 0; memset(HOST(p + 4), 0, 40); W32(p + 8, 1); rect(p + 28, w->x, w->y, w->x + w->w, w->y + w->h); return 1; }
uint32_t u32_SetWindowPlacement(CPU *c, uint32_t a) { Win *w = win_of(ARG(0)); uint32_t p = ARG(1); if (w) resize(c, w, (int)R32(p + 28), (int)R32(p + 32), (int)(R32(p + 36) - R32(p + 28)), (int)(R32(p + 40) - R32(p + 32)), 0); return w != NULL; }

/* ---- monitors and display modes ---- */
uint32_t u32_GetSystemMetrics(CPU *c, uint32_t a) {
    (void)c;
    switch (ARG(0)) {
    case 0: case 16: case 61: case 78: return scr_w();         /* SM_CXSCREEN, CXFULLSCREEN, CXMAXIMIZED, CXVIRTUALSCREEN */
    case 1: case 17: case 62: case 79: return scr_h();
    case 19: case 43: case 80: case 81: return ARG(0) == 43 ? 3 : 1;   /* mouse, buttons, monitors, same format */
    case 36: case 37: return 4;                                /* double click */
    case 13: case 14: case 11: case 12: return 32;             /* cursor, icon */
    case 49: case 50: return 16;
    default: return 0;
    }
}
static const uint16_t modes[][2] = {{640, 360}, {640, 480}, {800, 450}, {854, 480}, {960, 540}, {1024, 576}, {1024, 768}, {1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}};
uint32_t u32_EnumDisplaySettingsA(CPU *c, uint32_t a) {
    uint32_t i = ARG(1), p = ARG(2), w = scr_w(), h = scr_h(), k = 0, found = 0;
    (void)c;
    if (i < 0xFFFFFFFEu) {                                     /* the modes that fit, then the screen's own */
        for (uint32_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
            if (modes[m][0] > w || modes[m][1] > h || (modes[m][0] == w && modes[m][1] == h)) continue;
            if (k++ == i) { w = modes[m][0]; h = modes[m][1]; found = 1; break; }
        }
        if (!found && i != k) return 0;
    }
    uint32_t size = R16(p + 36);
    memset(HOST(p), 0, size >= 124 ? size : 124);
    snprintf((char *)HOST(p), 32, "Display");
    W16(p + 32, 0x0401); W16(p + 36, size ? size : 156);
    W32(p + 40, 0x5C0000u | 0x20u);                            /* bits, width, height, frequency, position */
    W32(p + 104, 32); W32(p + 108, w); W32(p + 112, h); W32(p + 120, 60);
    return 1;
}
uint32_t usf_mode_count(void);
int usf_mode_get(uint32_t i, uint32_t *w, uint32_t *h);
int usf_mode_get(uint32_t i, uint32_t *w, uint32_t *h) {      /* the same list for Direct3D; 0xFFFFFFFF: the current one */
    uint32_t sw = scr_w(), sh = scr_h(), k = 0;
    *w = sw; *h = sh;
    if (i == 0xFFFFFFFFu) return 1;
    for (uint32_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
        if (modes[m][0] > sw || modes[m][1] > sh || (modes[m][0] == sw && modes[m][1] == sh)) continue;
        if (k++ == i) { *w = modes[m][0]; *h = modes[m][1]; return 1; }
    }
    return i == k;
}
uint32_t usf_mode_count(void) { uint32_t w, h, n = 0; while (usf_mode_get(n, &w, &h)) n++; return n; }
uint32_t u32_ChangeDisplaySettingsA(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t u32_EnumDisplayDevicesA(CPU *c, uint32_t a) {
    uint32_t p = ARG(2);
    (void)c;
    if (ARG(1) > 0) return 0;
    memset(HOST(p + 4), 0, 420);
    snprintf((char *)HOST(p + 4), 32, ARG(0) ? "\\\\.\\DISPLAY1\\Monitor0" : "\\\\.\\DISPLAY1");
    snprintf((char *)HOST(p + 36), 128, ARG(0) ? "Generic PnP Monitor" : "Android GPU");
    W32(p + 164, ARG(0) ? 3u : 5u);                            /* attached, active / primary */
    return 1;
}
uint32_t u32_EnumDisplayMonitors(CPU *c, uint32_t a) {
    uint32_t r = gmalloc(16);
    rect(r, 0, 0, (int)scr_w(), (int)scr_h());
    guest_call(c, ARG(2), CONV_STDCALL, 4, HMON, 0u, r, ARG(3));
    gfree(r);
    return 1;
}
static uint32_t monitor_info(uint32_t p, int wide) {
    rect(p + 4, 0, 0, (int)scr_w(), (int)scr_h());
    rect(p + 20, 0, 0, (int)scr_w(), (int)scr_h());
    W32(p + 36, 1);                                            /* primary */
    if (R32(p) >= (wide ? 104u : 72u)) { if (wide) utf8_to_w("\\\\.\\DISPLAY1", p + 40, 32); else snprintf((char *)HOST(p + 40), 32, "\\\\.\\DISPLAY1"); }
    return 1;
}
uint32_t u32_GetMonitorInfoA(CPU *c, uint32_t a) { (void)c; return monitor_info(ARG(1), 0); }
uint32_t u32_GetMonitorInfoW(CPU *c, uint32_t a) { (void)c; return monitor_info(ARG(1), 1); }
uint32_t u32_MonitorFromWindow(CPU *c, uint32_t a) { (void)c; (void)a; return HMON; }
uint32_t u32_SystemParametersInfoW(CPU *c, uint32_t a) { (void)c; if (ARG(0) == 0x30u && ARG(2)) rect(ARG(2), 0, 0, (int)scr_w(), (int)scr_h()); return 1; }
uint32_t u32_SystemParametersInfoA(CPU *c, uint32_t a) { return u32_SystemParametersInfoW(c, a); }
uint32_t u32_GetDC(CPU *c, uint32_t a) { (void)c; return 0x00050000u | (ARG(0) & 0xFFFFu); }
uint32_t u32_ReleaseDC(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_SetProcessDPIAware(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

/* ---- keyboard, mouse, cursor ---- */
uint32_t u32_GetAsyncKeyState(CPU *c, uint32_t a) { (void)c; return ARG(0) < 256 && (keys[ARG(0)] & 0x80) ? 0xFFFF8000u : 0; }
uint32_t u32_GetKeyState(CPU *c, uint32_t a) { (void)c; uint32_t k = ARG(0) & 255u; return (keys[k] & 0x80 ? 0xFFFFFF80u : 0) | (keys[k] & 1u); }
uint32_t u32_GetKeyboardState(CPU *c, uint32_t a) { (void)c; memcpy(HOST(ARG(0)), keys, 256); return 1; }
uint32_t u32_SetKeyboardState(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_GetKeyboardLayout(CPU *c, uint32_t a) { (void)c; (void)a; return 0x04090409u; }
uint32_t u32_LoadKeyboardLayoutA(CPU *c, uint32_t a) { (void)c; (void)a; return 0x04090409u; }
uint32_t u32_MapVirtualKeyExA(CPU *c, uint32_t a) {
    uint32_t v = ARG(0);
    (void)c;
    switch (ARG(1)) {
    case 0: case 4: return scan_of(v & 0xFF) & 0xFFu;          /* key -> scan code */
    case 1: case 3: for (uint32_t k = 1; k < 255; k++) if (scan_of(k) && (scan_of(k) & 0xFFu) == (v & 0xFFu)) return k; return 0;
    case 2: if (v >= 'A' && v <= 'Z') return v; { uint32_t s = keys[0x10]; keys[0x10] = 0; uint32_t r = char_of(v); keys[0x10] = (uint8_t)s; return r; }
    }
    return 0;
}
uint32_t u32_MapVirtualKeyA(CPU *c, uint32_t a) { return u32_MapVirtualKeyExA(c, a); }
uint32_t u32_MapVirtualKeyW(CPU *c, uint32_t a) { return u32_MapVirtualKeyExA(c, a); }
uint32_t u32_ToUnicodeEx(CPU *c, uint32_t a) { (void)c; uint32_t ch = char_of(ARG(0) & 0xFF); if (!ch || !ARG(4)) return 0; W16(ARG(3), ch); if (ARG(4) > 1) W16(ARG(3) + 2, 0); return 1; }
uint32_t u32_GetKeyNameTextW(CPU *c, uint32_t a) {
    uint32_t sc = (ARG(0) >> 16) & 0x1FFu, vk = 0;
    char n[32] = "";
    (void)c;
    for (uint32_t k = 1; k < 255 && !vk; k++) if (scan_of(k) == sc) vk = k;
    static const struct { uint32_t vk; const char *n; } t[] = {{0x0D, "Enter"}, {0x1B, "Esc"}, {0x08, "Backspace"}, {0x09, "Tab"}, {0x20, "Space"}, {0x25, "Left"}, {0x26, "Up"},
        {0x27, "Right"}, {0x28, "Down"}, {0x10, "Shift"}, {0x11, "Ctrl"}, {0x12, "Alt"}, {0x2D, "Insert"}, {0x2E, "Delete"}, {0x24, "Home"}, {0x23, "End"}, {0x21, "Page Up"}, {0x22, "Page Down"}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i].vk == vk) snprintf(n, sizeof n, "%s", t[i].n);
    if (!n[0] && vk >= 0x70 && vk <= 0x7B) snprintf(n, sizeof n, "F%u", vk - 0x6F);
    if (!n[0] && vk) snprintf(n, sizeof n, "%c", (char)(vk < 128 ? vk : '?'));
    if (!n[0] || !ARG(2)) return 0;
    utf8_to_w(n, ARG(1), ARG(2));
    return (uint32_t)wlen(ARG(1));
}
uint32_t u32_GetCursorPos(CPU *c, uint32_t a) { (void)c; Win *w = win_of(g_main); W32(ARG(0), (uint32_t)(mouse_x + (w ? w->x : 0))); W32(ARG(0) + 4, (uint32_t)(mouse_y + (w ? w->y : 0))); return 1; }
uint32_t u32_SetCursorPos(CPU *c, uint32_t a) { (void)c; Win *w = win_of(g_main); mouse_x = (int)ARG(0) - (w ? w->x : 0); mouse_y = (int)ARG(1) - (w ? w->y : 0); return 1; }
uint32_t u32_SetCursor(CPU *c, uint32_t a) { (void)c; uint32_t o = g_cursor; g_cursor = ARG(0); return o; }
uint32_t u32_ShowCursor(CPU *c, uint32_t a) { (void)c; cursor_count += ARG(0) ? 1 : -1; return (uint32_t)cursor_count; }
uint32_t u32_ClipCursor(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t u32_GetCaretBlinkTime(CPU *c, uint32_t a) { (void)c; (void)a; return 530; }
#define ID_(name, v) uint32_t u32_##name(CPU *c, uint32_t a) { (void)c; (void)a; return v; }
ID_(LoadCursorA, 0x00060001u) ID_(LoadCursorW, 0x00060001u) ID_(LoadIconA, 0x00060002u) ID_(LoadIconW, 0x00060002u) ID_(LoadImageW, 0x00060003u)
ID_(CopyImage, 0x00060004u) ID_(CreateIconIndirect, 0x00060005u) ID_(DestroyIcon, 1) ID_(DestroyCursor, 1)

/* ---- raw input: accepted, no devices (the keyboard and the pad come as messages and XInput) ---- */
ID_(RegisterRawInputDevices, 1) ID_(GetRawInputData, 0xFFFFFFFFu) ID_(GetRawInputBuffer, 0) ID_(GetRawInputDeviceInfoA, 0xFFFFFFFFu) ID_(GetRawInputDeviceInfoW, 0xFFFFFFFFu)
uint32_t u32_GetRawInputDeviceList(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W32(ARG(1), 0); return 0; }
uint32_t u32_GetRegisteredRawInputDevices(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W32(ARG(1), 0); return 0; }
ID_(RegisterDeviceNotificationW, 0x00070001u) ID_(UnregisterDeviceNotification, 1)

/* ---- dialogs and message boxes ---- */
static uint32_t message_box(const char *text, const char *title, uint32_t type) {
    fprintf(stderr, "usf: MESSAGE BOX [%s] %s\n", title, text);
    if (!g_headless && video_ready) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title, text, g_window);
    return (type & 0xFu) == 4 || (type & 0xFu) == 3 ? 6 : 1;    /* IDYES, IDOK */
}
uint32_t u32_MessageBoxW(CPU *c, uint32_t a) { char t[2048], n[256] = ""; (void)c; w2utf8(ARG(1), t, sizeof t); if (ARG(2)) w2utf8(ARG(2), n, sizeof n); return message_box(t, n, ARG(3)); }
uint32_t u32_MessageBoxA(CPU *c, uint32_t a) { (void)c; return message_box(STR(ARG(1)), ARG(2) ? STR(ARG(2)) : "", ARG(3)); }
static uint32_t dialog(const char *what, uint32_t tpl) { fprintf(stderr, "usf: %s, template %u: answered OK\n", what, tpl); return 1; }
uint32_t u32_DialogBoxParamW(CPU *c, uint32_t a) { (void)c; return dialog("dialog box", ARG(1)); }
uint32_t u32_DialogBoxParamA(CPU *c, uint32_t a) { (void)c; return dialog("dialog box", ARG(1)); }
ID_(CreateDialogParamA, 0) ID_(CreateDialogParamW, 0) ID_(EndDialog, 1) ID_(GetDlgItem, 0) ID_(IsDlgButtonChecked, 0) ID_(CheckDlgButton, 1) ID_(IsDialogMessageW, 0)
ID_(SendDlgItemMessageW, 0) ID_(SetDlgItemTextA, 1) ID_(SetDlgItemTextW, 1)

/* ---- clipboard (text, inside the game) ---- */
static uint32_t clip_h, clip_f;
ID_(OpenClipboard, 1) ID_(CloseClipboard, 1)
uint32_t u32_EmptyClipboard(CPU *c, uint32_t a) { (void)c; (void)a; clip_h = 0; return 1; }
uint32_t u32_IsClipboardFormatAvailable(CPU *c, uint32_t a) { (void)c; return clip_h && clip_f == ARG(0); }
uint32_t u32_GetClipboardData(CPU *c, uint32_t a) { (void)c; return clip_h && clip_f == ARG(0) ? clip_h : 0; }
uint32_t u32_SetClipboardData(CPU *c, uint32_t a) { (void)c; clip_f = ARG(0); clip_h = ARG(1); return clip_h; }

/* ---- desktop objects ---- */
ID_(GetProcessWindowStation, 0x00080001u) ID_(GetThreadDesktop, 0x00080002u)
static uint32_t user_object(CPU *c, uint32_t a, int wide) {
    const char *n = ARG(0) == 0x00080001u ? "WinSta0" : "Default";
    uint32_t need = ARG(1) == 1 ? 12u : ((uint32_t)strlen(n) + 1) * (wide ? 2u : 1u);
    if (ARG(4)) W32(ARG(4), need);
    if (ARG(3) < need) { set_last_error(c, 122); return 0; }
    if (ARG(1) == 1) { W32(ARG(2), 0); W32(ARG(2) + 4, 0); W32(ARG(2) + 8, 1); }                   /* WSF_VISIBLE */
    else if (wide) utf8_to_w(n, ARG(2), need / 2); else memcpy(HOST(ARG(2)), n, need);
    return 1;
}
uint32_t u32_GetUserObjectInformationA(CPU *c, uint32_t a) { return user_object(c, a, 0); }
uint32_t u32_GetUserObjectInformationW(CPU *c, uint32_t a) { return user_object(c, a, 1); }

/* ---- wsprintf: %s is a string of the function's own width; %d %u %x %X %c %%, with width / zero padding ---- */
static uint32_t wsprintf_(uint32_t out, uint32_t fmt, uint32_t argp, int wide) {
    char f[1024], buf[2048];
    size_t o = 0;
    if (wide) w2utf8(fmt, f, sizeof f); else snprintf(f, sizeof f, "%s", STR(fmt));
    for (const char *p = f; *p && o < sizeof buf - 64; p++) {
        if (*p != '%') { buf[o++] = *p; continue; }
        char spec[24] = "%";
        int k = 1, big = 0, other = 0;
        for (p++; *p && strchr("-#0123456789.lhI6", *p) && k < 16; p++) {
            if (*p == 'l') { big = 1; continue; }
            if (*p == 'h') { other = 1; continue; }
            if (p[0] == 'I' && p[1] == '6') { p += 2; continue; }
            spec[k++] = *p;
        }
        if (!*p) break;
        if (*p == '%') { buf[o++] = '%'; continue; }
        if (*p == 's' || *p == 'S') {
            char s[1024];
            int w = (wide && !other) || (big && *p == 's') ? 1 : 0;
            if (*p == 'S') w = !wide;
            if (w) w2utf8(R32(argp), s, sizeof s); else snprintf(s, sizeof s, "%s", STR(R32(argp)));
            spec[k++] = 's'; spec[k] = 0;
            o += (size_t)snprintf(buf + o, sizeof buf - o, spec, s);
        } else {
            spec[k++] = *p == 'i' ? 'd' : *p == 'p' ? 'X' : *p; spec[k] = 0;
            if (!strchr("duxXc", spec[k - 1])) continue;
            o += (size_t)snprintf(buf + o, sizeof buf - o, spec, R32(argp));
        }
        argp += 4;
    }
    if (o >= sizeof buf) o = sizeof buf - 1;
    if (o > 1023) o = 1023;
    buf[o] = 0;
    if (wide) { utf8_to_w(buf, out, 1024); return (uint32_t)wlen(out); }
    memcpy(HOST(out), buf, o + 1);
    return (uint32_t)o;
}
uint32_t x_wsprintfW(CPU *c, uint32_t a) { (void)c; return wsprintf_(ARG(0), ARG(1), a + 8u, 1); }
uint32_t x_wsprintfA(CPU *c, uint32_t a) { (void)c; return wsprintf_(ARG(0), ARG(1), a + 8u, 0); }
uint32_t u32_wvsprintfA(CPU *c, uint32_t a) { (void)c; return wsprintf_(ARG(0), ARG(1), ARG(2), 0); }

/* the window sizes for the renderer */
int usf_window_size(int *w, int *h);
int usf_window_size(int *w, int *h) { Win *m = win_of(g_main); if (!m) return 0; *w = m->w; *h = m->h; return 1; }
__attribute__((constructor)) static void desktop_window(void) { wins[0].used = wins[0].visible = 1; }
