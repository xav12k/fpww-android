/* Achievements: the pieces shared by the Steam stats layer, the export for other apps and the unlock toast.
 *
 * What it is for: steam_schema.c reads the names, descriptions and icon names from the user's own Steam schema file
 * (never shipped), steam_stats.c answers ISteamUserStats011 and keeps the unlock store, ach_export.c writes the
 * files the user's other apps read (conquistas.json, saves.json, a mirror of the saves), and d3d9/ach_toast.c shows
 * "Achievement unlocked" over the game's picture. See docs/studies/achievements-saves-android-export.md.
 * What it does not do: online achievements (the game earns them itself; we only record them).
 */
#ifndef USF_ACH_H
#define USF_ACH_H

#include <stdint.h>

#define ACH_GAME "ultra-street-fighter-iv"     /* the export folder's name and the JSON files' "jogo" */
#define ACH_MAX 128                            /* the game has 67 */

/* ---- the schema (steam_schema.c) ---- */
enum { ACH_NLANG = 20 };
typedef struct {
    const char *id;                            /* API name, ACH_ID_* */
    const char *name[ACH_NLANG], *desc[ACH_NLANG];   /* by language index (ach_lang_names), NULL when absent */
    const char *icon, *icon_gray;              /* file names on Steam's CDN (<sha1>.jpg), NULL when absent */
    int hidden;
} AchDef;
extern const char *const ach_lang_names[ACH_NLANG];   /* Steam's language names, [0] = "english" */
int schema_load(void);                         /* once; the number of achievements found (0 without a schema) */
int schema_count(void);
const AchDef *schema_get(int i);
const AchDef *schema_find(const char *id);
int ach_lang(void);                            /* USF_ACH_LANG, else the system locale, else english */
int ach_lang_is_pt(void);                      /* the chosen language is Portuguese (toast header, JSON texts) */
const char *ach_text(const AchDef *d, int desc);   /* in ach_lang(), else English, else NULL */
void ach_readable_id(const char *id, char *out, int n);   /* "ACH_ID_TRIAL_CLEAR_0" -> "Trial Clear 0" */

/* ---- the unlock store (steam_stats.c) ---- */
typedef struct { const char *id; const AchDef *def; int64_t unlocked; } AchState;   /* unlocked: Unix s, 0 = no */
int ach_list(AchState *out, int max);          /* every known achievement, the schema's order first */

/* ---- the export for other apps (ach_export.c) ---- */
void ach_export_start(void);                   /* the folder, jogo.lock, the worker; the first save mirror */
void ach_export_achievements(void);            /* rewrite conquistas.json (in the worker) */
void ach_export_saves_changed(void);           /* a save file changed: mirror + saves.json 2 s after the last one */
void ach_export_exit(void);                    /* remove jogo.lock (the process exits) */
const char *ach_data_path(char *out, int n, const char *rel);   /* <data>/achievements/<rel> */

/* ---- the toast (d3d9/ach_toast.c) ---- */
/* one new unlock: its name, description, the pack's decoded icon (NULL: the trophy); gold = it completes 100% */
void ach_toast_push(const char *title, const char *desc, const char *icon_ppm, int gold);

#endif
