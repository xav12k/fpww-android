/* XInput for the game: physical controllers through SDL3, and the touch pad (sent as keys) as player 1's pad.
 *
 * What it does: XInputGetState fills XINPUT_STATE from the SDL gamepad of that index; player 1 also gets the
 * keyboard: arrows / WASD = d-pad, U I O = LP MP HP (X, Y, RB), J K L = LK MK HK (A, B, RT), Enter = Start,
 * Backspace / Esc = Back, Q = LB (3 punches), E = LT (3 kicks). XInputGetCapabilities reports a standard gamepad.
 * Street Fighter IV's default pad layout maps X/Y/RB to light/medium/heavy punch and A/B/RT to the kicks.
 * What it does not do: rumble (XInputSetState is accepted and ignored), more than 4 pads.
 */
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#include "hle.h"

static SDL_Gamepad *pads[4];
static uint32_t packet;

static void open_pads(void) {
    static int inited;
    if (!inited) { SDL_InitSubSystem(SDL_INIT_GAMEPAD); inited = 1; }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; i < 4; i++) {
        if (pads[i] && !SDL_GamepadConnected(pads[i])) { SDL_CloseGamepad(pads[i]); pads[i] = NULL; }
        if (!pads[i] && i < n) pads[i] = SDL_OpenGamepad(ids[i]);
    }
    SDL_free(ids);
}

static int16_t axis(SDL_Gamepad *g, SDL_GamepadAxis a, int invert) {
    int v = SDL_GetGamepadAxis(g, a);
    if (invert) v = -v - 1;
    return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

/* USF_INPUT="600-610:S;700-705:A;..." presses buttons on pad 0 during frame ranges (unattended tests).
 * Letters: U D L R (d-pad), S start, K back, A B X Y, 1 = LB, 2 = RB, 3 = LT, 4 = RT.
 * A range may repeat a 6-frame press: "1000-1600/40:A" presses A at 1000, 1040, ... And a range may count from an
 * event of the runtime instead of from frame 0: "joined+90-96:A" (90 frames after the event "joined"); before the
 * event happens such a range is not active. Events (usf_input_event): "lobby" we created an online lobby, "joined"
 * a player joined ours, "entered" we entered someone's lobby (steam_matchmaking.c), "battle" the match's input
 * stream began (40 packets on channel 1001 within a second, steam_networking.c). Each instance of the game reads
 * its own USF_INPUT, so two instances can play two different scripts. */
uint32_t g_frames;                                            /* frames presented (the renderer counts) */
uint32_t usf_frame(void) { return g_frames; }
static struct { char name[16]; uint32_t frame; } events[8];
static int nevents;
void usf_input_event(const char *name) {
    for (int i = 0; i < nevents; i++) if (!strcmp(events[i].name, name)) return;   /* the first time counts */
    if (nevents == 8) return;
    snprintf(events[nevents].name, sizeof events[nevents].name, "%s", name);
    events[nevents++].frame = g_frames;
    fprintf(stderr, "usf: input event \"%s\" at frame %u\n", name, g_frames);
}
int usf_input_event_seen(const char *name) {
    for (int i = 0; i < nevents; i++) if (!strcmp(events[i].name, name)) return 1;
    return 0;
}
static int event_frame(const char *name, size_t n, uint32_t *out) {
    for (int i = 0; i < nevents; i++)
        if (strlen(events[i].name) == n && !strncmp(events[i].name, name, n)) { *out = events[i].frame; return 1; }
    return 0;
}
/* frame lists for the capture switches: "N" (that frame), "A-B" or "A-B/K" (every K-th), each optionally counted
 * from an event ("battle+300", "battle+120-900/2"), separated by commas */
int usf_frame_listed(const char *spec, uint32_t now) {
    for (const char *p = spec; p && *p;) {
        uint32_t base = 0;
        int ok = 1;
        if (*p >= 'a' && *p <= 'z') {
            size_t n = strcspn(p, "+,");
            ok = p[n] == '+' && event_frame(p, n, &base);
            p += n + (p[n] == '+');
        }
        char *e;
        unsigned long a = strtoul(p, &e, 10), b = a, k = 1;
        if (*e == '-') b = strtoul(e + 1, &e, 10);
        if (*e == '/') k = strtoul(e + 1, &e, 10);
        if (ok && now >= base + a && now <= base + b && (now - base - a) % (k ? k : 1) == 0) return 1;
        p = strchr(p, ',');
        if (p) p++;
    }
    return 0;
}
/* USF_INPUT_CMD=<file> (tests, a remote control): each line added to the file is a press of those buttons (the
 * USF_INPUT letters, e.g. "A", "D", "S", "AX") for 6 frames, then 6 frames released, one line after the other; the
 * line "SHOT" writes the next frame as a capture (USF_SHOT_DIR). Read as it grows, from where it was at start. */
int usf_shot_request;
static uint16_t keys_bits(const char *k, uint8_t *lt, uint8_t *rt);
static uint16_t remote(uint8_t *lt, uint8_t *rt) {
    static FILE *f;
    static int tried, busy;
    static uint32_t since;
    static char cur[32], line[64];
    const char *path = getenv("USF_INPUT_CMD");
    if (!path) return 0;
    if (!f && !tried) { tried = 1; f = fopen(path, "r"); if (f) fseek(f, 0, SEEK_END); }
    if (!f) { f = fopen(path, "r"); if (!f) return 0; }
    /* a press: 6 frames down, 6 up, counted in frames (the game polls the pad several times a frame: counting
       polls made a press shorter than a frame, and some menus never saw it) */
    if (busy) {
        uint32_t d = g_frames - since;
        if (d < 12) return d < 6 ? keys_bits(cur, lt, rt) : 0;
        busy = 0;
    }
    clearerr(f);
    if (!fgets(line, sizeof line, f)) return 0;
    line[strcspn(line, "\r\n")] = 0;
    if (!strcmp(line, "SHOT")) { usf_shot_request = 1; return 0; }
    snprintf(cur, sizeof cur, "%s", line);
    busy = 1;
    since = g_frames;
    return keys_bits(cur, lt, rt);
}
static uint16_t keys_bits(const char *k, uint8_t *lt, uint8_t *rt) {
    uint16_t b = 0;
    for (; *k; k++)
        switch (*k) {
        case 'U': b |= 0x0001; break; case 'D': b |= 0x0002; break; case 'L': b |= 0x0004; break;
        case 'R': b |= 0x0008; break; case 'S': b |= 0x0010; break; case 'K': b |= 0x0020; break;
        case 'A': b |= 0x1000; break; case 'B': b |= 0x2000; break; case 'X': b |= 0x4000; break;
        case 'Y': b |= 0x8000; break; case '1': b |= 0x0100; break; case '2': b |= 0x0200; break;
        case '3': *lt = 255; break; case '4': *rt = 255; break;
        }
    return b;
}
static uint16_t scripted(uint8_t *lt, uint8_t *rt);
uint16_t usf_scripted_buttons(void) { uint8_t l = 0, r = 0; return scripted(&l, &r); }
static uint16_t scripted(uint8_t *lt, uint8_t *rt) {
    uint16_t rb = remote(lt, rt);
    const char *sc = getenv("USF_INPUT");
    if (!sc) return rb;
    uint16_t b = rb;
    uint32_t now = g_frames;
    for (const char *p = sc; *p;) {
        unsigned f1 = 0, f2 = 0, every = 0;
        char keys[32] = {0};
        uint32_t base = 0;
        int ok = 1;
        const char *q = p;
        if ((*q >= 'a' && *q <= 'z')) {                       /* an event anchor: name+ */
            size_t n = strcspn(q, "+;");
            ok = q[n] == '+' && event_frame(q, n, &base);
            q += n + (q[n] == '+');
        }
        int got = sscanf(q, "%u-%u/%u:%31[^;]", &f1, &f2, &every, keys);
        if (got != 4) { every = 0; got = sscanf(q, "%u-%u:%31[^;]", &f1, &f2, keys) == 3 ? 4 : 0; }
        f1 += base;
        f2 += base;
        if (ok && got == 4 && now >= f1 && now <= f2 && (!every || (now - f1) % every < 6))
            for (char *k = keys; *k; k++)
                switch (*k) {
                case 'U': b |= 0x0001; break; case 'D': b |= 0x0002; break; case 'L': b |= 0x0004; break;
                case 'R': b |= 0x0008; break; case 'S': b |= 0x0010; break; case 'K': b |= 0x0020; break;
                case 'A': b |= 0x1000; break; case 'B': b |= 0x2000; break; case 'X': b |= 0x4000; break;
                case 'Y': b |= 0x8000; break; case '1': b |= 0x0100; break; case '2': b |= 0x0200; break;
                case '3': *lt = 255; break; case '4': *rt = 255; break;
                }
        p = strchr(p, ';');
        if (!p) break;
        p++;
    }
    return b;
}

uint32_t x_XInputGetState(CPU *c, uint32_t a) {
    (void)c;
    uint32_t idx = ARG(0), st = ARG(1);
    if (idx > 3) return 1167;
    open_pads();
    uint16_t b = 0;
    uint8_t lt = 0, rt = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    int connected = 0;
    /* player 1 is XInput 0: the keyboard, the touch pad (it sends keys) and the first controller together; the other
     * controllers are XInput 1-3. Nothing is also shown through DirectInput, so no key moves two players. */
    SDL_Gamepad *g = pads[idx];
    if (g) {
        connected = 1;
        static const struct { SDL_GamepadButton s; uint16_t x; } map[] = {
            {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
            {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
            {SDL_GAMEPAD_BUTTON_START, 0x0010}, {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
            {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},
            {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
            {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000}, {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
            {SDL_GAMEPAD_BUTTON_WEST, 0x4000}, {SDL_GAMEPAD_BUTTON_NORTH, 0x8000}};
        for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (SDL_GetGamepadButton(g, map[i].s)) b |= map[i].x;
        lt = (uint8_t)(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) >> 7);
        rt = (uint8_t)(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >> 7);
        lx = axis(g, SDL_GAMEPAD_AXIS_LEFTX, 0); ly = axis(g, SDL_GAMEPAD_AXIS_LEFTY, 1);
        rx = axis(g, SDL_GAMEPAD_AXIS_RIGHTX, 0); ry = axis(g, SDL_GAMEPAD_AXIS_RIGHTY, 1);
    }
    if (idx == 0) {                                            /* the keyboard is player 1 */
        connected = 1;
        const bool *k = SDL_GetKeyboardState(NULL);
        if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) b |= 0x0001;
        if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S]) b |= 0x0002;
        if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]) b |= 0x0004;
        if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) b |= 0x0008;
        if (k[SDL_SCANCODE_RETURN]) b |= 0x0010;
        if (k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_ESCAPE]) b |= 0x0020;
        if (k[SDL_SCANCODE_U]) b |= 0x4000;                    /* LP = X */
        if (k[SDL_SCANCODE_I]) b |= 0x8000;                    /* MP = Y */
        if (k[SDL_SCANCODE_O]) b |= 0x0200;                    /* HP = RB */
        if (k[SDL_SCANCODE_J]) b |= 0x1000;                    /* LK = A */
        if (k[SDL_SCANCODE_K]) b |= 0x2000;                    /* MK = B */
        if (k[SDL_SCANCODE_L]) rt = 255;                       /* HK = RT */
        if (k[SDL_SCANCODE_Q]) b |= 0x0100;                    /* 3P = LB */
        if (k[SDL_SCANCODE_E]) lt = 255;                       /* 3K = LT */
        b |= scripted(&lt, &rt);
    }
    if (!connected) return 1167;                               /* ERROR_DEVICE_NOT_CONNECTED */
    W32(st, ++packet);
    W16(st + 4, b); W8(st + 6, lt); W8(st + 7, rt);
    W16(st + 8, (uint16_t)lx); W16(st + 10, (uint16_t)ly); W16(st + 12, (uint16_t)rx); W16(st + 14, (uint16_t)ry);
    return 0;
}

uint32_t x_XInputGetCapabilities(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) > 3) return 1167;
    open_pads();
    if (ARG(0) != 0 && !pads[ARG(0)]) return 1167;
    uint32_t p = ARG(2);
    memset(HOST(p), 0, 20);
    W8(p, 1);                                                  /* XINPUT_DEVTYPE_GAMEPAD */
    W8(p + 1, 1);                                              /* XINPUT_DEVSUBTYPE_GAMEPAD */
    W16(p + 4, 0xF3FF);
    W8(p + 6, 255); W8(p + 7, 255);
    return 0;
}

uint32_t x_XInputSetState(CPU *c, uint32_t a) { (void)c; return ARG(0) <= 3 ? 0 : 1167; }
uint32_t x_XInputEnable(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t x_XInputGetBatteryInformation(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) > 3 || (ARG(0) && !pads[ARG(0)])) return 1167;
    W8(ARG(2), 1); W8(ARG(2) + 1, 3);                          /* wired, full */
    return 0;
}
