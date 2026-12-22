/* The import table built from imports_list.h, and the lookup the loader and GetProcAddress use.
 *
 * What it does: declares every implementation as a weak symbol (k32_<name>, u32_<name>, x_<name>), so a function
 * nobody wrote yet is NULL and the dispatcher reports it; builds one array of HleImport; hle_find matches a DLL name
 * (case-insensitive, with or without ".dll") and a function name or "#ordinal".
 * What it does not do: implement anything.
 */
#include <string.h>
#include <strings.h>

#include "hle.h"

#define K(name, n) uint32_t k32_##name(CPU *c, uint32_t a) __attribute__((weak));
#define U(name, n) uint32_t u32_##name(CPU *c, uint32_t a) __attribute__((weak));
#define S(dll, name, n) uint32_t x_##name(CPU *c, uint32_t a) __attribute__((weak));
#define C(dll, name) uint32_t x_##name(CPU *c, uint32_t a) __attribute__((weak));
#include "imports_list.h"
#undef K
#undef U
#undef S
#undef C

static const HleImport table[] = {
#define K(name, n) {"kernel32.dll", #name, n, CONV_STDCALL, k32_##name},
#define U(name, n) {"user32.dll", #name, n, CONV_STDCALL, u32_##name},
#define S(dll, name, n) {dll, #name, n, CONV_STDCALL, x_##name},
#define C(dll, name) {dll, #name, 0, CONV_CDECL, x_##name},
#include "imports_list.h"
#undef K
#undef U
#undef S
#undef C
    {NULL, NULL, 0, 0, NULL},
};

static int same_dll(const char *a, const char *b) {
    size_t la = strcspn(a, "."), lb = strcspn(b, ".");
    return la == lb && !strncasecmp(a, b, la);
}

const HleImport *hle_find(const char *dll, const char *name) {
    for (const HleImport *t = table; t->dll; t++)
        if (same_dll(t->dll, dll) && !strcmp(t->name, name)) return t;
    /* GetProcAddress on a DLL we know may ask for a function the game did not import: match the name only */
    if (dll[0] == '*')
        for (const HleImport *t = table; t->dll; t++)
            if (!strcmp(t->name, name)) return t;
    return NULL;
}

/* ---- which DLLs exist, and GetProcAddress on them ---- */
HleFn steam_proc(const char *name);                          /* hle_steam.c */
static int steam_dll(const char *b) {
    static const char *const n[] = {"csteamworks.dll", "steam_api.dll", "steamclient.dll", "gameoverlayrenderer.dll", NULL};
    for (int i = 0; n[i]; i++) if (!strcmp(n[i], b)) return 1;
    return 0;
}
int hle_replaces_dll(const char *dll);
int hle_replaces_dll(const char *dll) { return steam_dll(dll); }   /* ours is used even when the game ships the file */
int hle_knows_dll(const char *dll);
int hle_knows_dll(const char *dll) {
    if (steam_dll(dll)) return 1;
    for (const HleImport *t = table; t->dll; t++) if (same_dll(t->dll, dll)) return 1;
    return !strcmp(dll, "ntdll.dll") || !strcmp(dll, "xinput1_4.dll");
}
uint32_t hle_proc(const char *dll, const char *name);
uint32_t hle_proc(const char *dll, const char *name) {
    if (steam_dll(dll) && !strncmp(name, "Unity", 5)) return 0;      /* UnityPluginLoad...: the real ones have none */
    if (steam_dll(dll)) return usf_thunk_fn(name, steam_proc(name), 0, CONV_CDECL);
    const HleImport *t = hle_find(!strcmp(dll, "xinput1_4.dll") ? "xinput1_3.dll" : dll, name);
    return t && t->fn ? usf_thunk_fn(name, t->fn, t->nargs, t->conv) : 0;
}
