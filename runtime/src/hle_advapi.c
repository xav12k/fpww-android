/* advapi32: the registry (Unity's PlayerPrefs live there), random numbers, security stubs.
 *
 * What it does: keeps registry values in memory and in <data>/registry.txt (one line per value: key, name, type and
 * the bytes in hexadecimal); every change is written back. CryptGenRandom is the system's random source. Tokens, SIDs
 * and ACLs answer "a normal user".
 * What it does not do: real security, hashing and signature checks (they fail, which their callers accept).
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>

#include "hash.h"
#include "hle.h"
#include "thread.h"

typedef struct Val { char key[256], name[128]; uint32_t type, len; uint8_t *data; struct Val *next; } Val;
static Val *vals;
static int loaded;
static pthread_mutex_t rlock = PTHREAD_MUTEX_INITIALIZER;

static void reg_path(char *p, size_t n) { snprintf(p, n, "%s/registry.txt", g_data_dir); }
static void reg_load(void) {
    char p[1100], *line = NULL;
    size_t cap = 0;
    ssize_t n;
    if (loaded) return;
    loaded = 1;
    reg_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    while ((n = getline(&line, &cap, f)) > 0) {
        char *key = strtok(line, "\t"), *name = strtok(NULL, "\t"), *type = strtok(NULL, "\t"), *hex = strtok(NULL, "\t\r\n");
        if (!key || !name || !type) continue;
        Val *v = calloc(1, sizeof *v);
        snprintf(v->key, sizeof v->key, "%s", key);
        snprintf(v->name, sizeof v->name, "%s", !strcmp(name, "@") ? "" : name);
        v->type = (uint32_t)atoi(type);
        v->len = hex ? (uint32_t)(strlen(hex) / 2) : 0;
        v->data = malloc(v->len + 1);
        for (uint32_t i = 0; i < v->len; i++) { unsigned b = 0; sscanf(hex + 2 * i, "%2x", &b); v->data[i] = (uint8_t)b; }
        v->next = vals;
        vals = v;
    }
    free(line);
    fclose(f);
}
static void reg_save(void) {
    char p[1100], t[1110];
    reg_path(p, sizeof p);
    snprintf(t, sizeof t, "%s.new", p);
    FILE *f = fopen(t, "w");
    if (!f) return;
    for (Val *v = vals; v; v = v->next) {
        fprintf(f, "%s\t%s\t%u\t", v->key, v->name[0] ? v->name : "@", v->type);
        for (uint32_t i = 0; i < v->len; i++) fprintf(f, "%02x", v->data[i]);
        fprintf(f, "\n");
    }
    fclose(f);
    rename(t, p);
}

typedef struct { char key[256]; } Key;
static int key_name(uint32_t h, char *out, size_t n) {
    static const char *const roots[] = {"HKCR", "HKCU", "HKLM", "HKU"};
    if (h >= 0x80000000u && h < 0x80000004u) { snprintf(out, n, "%s", roots[h - 0x80000000u]); return 1; }
    Key *k = handle_get(h, H_OTHER);
    if (!k) return 0;
    snprintf(out, n, "%s", k->key);
    return 1;
}
static int full_key(uint32_t h, uint32_t sub, int wide, char *out, size_t n) {
    char s[256] = "";
    if (!key_name(h, out, n)) return 0;
    if (sub) { if (wide) w2utf8(sub, s, sizeof s); else snprintf(s, sizeof s, "%s", STR(sub)); }
    if (s[0]) { size_t l = strlen(out); snprintf(out + l, n - l, "\\%s", s); }
    return 1;
}
static int key_exists(const char *k) {
    size_t l = strlen(k);
    for (Val *v = vals; v; v = v->next) if (!strncasecmp(v->key, k, l) && (!v->key[l] || v->key[l] == '\\')) return 1;
    return 0;
}
static uint32_t key_handle(const char *k) { Key *o = calloc(1, sizeof *o); snprintf(o->key, sizeof o->key, "%s", k); return handle_new(H_OTHER, o); }

static uint32_t reg_open(uint32_t h, uint32_t sub, uint32_t out, int wide, int create, uint32_t disp) {
    char k[256];
    if (!full_key(h, sub, wide, k, sizeof k)) return 6;
    pthread_mutex_lock(&rlock);
    reg_load();
    int have = key_exists(k);
    pthread_mutex_unlock(&rlock);
    usf_log("registry: %s %s%s\n", create ? "create" : "open", k, have ? "" : " (new)");
    if (!have && !create) { W32(out, 0); return 2; }          /* ERROR_FILE_NOT_FOUND */
    W32(out, key_handle(k));
    if (disp) W32(disp, have ? 2 : 1);
    return 0;
}
uint32_t x_RegOpenKeyExW(CPU *c, uint32_t a) { (void)c; return reg_open(ARG(0), ARG(1), ARG(4), 1, 0, 0); }
uint32_t x_RegOpenKeyExA(CPU *c, uint32_t a) { (void)c; return reg_open(ARG(0), ARG(1), ARG(4), 0, 0, 0); }
uint32_t x_RegCreateKeyW(CPU *c, uint32_t a) { (void)c; return reg_open(ARG(0), ARG(1), ARG(2), 1, 1, 0); }
uint32_t x_RegCreateKeyExW(CPU *c, uint32_t a) { (void)c; return reg_open(ARG(0), ARG(1), ARG(7), 1, 1, ARG(8)); }
uint32_t x_RegCloseKey(CPU *c, uint32_t a) { (void)c; Key *k = handle_get(ARG(0), H_OTHER); if (k) { handle_close(ARG(0)); free(k); } return 0; }

static Val *find_val(const char *k, const char *n) {
    for (Val *v = vals; v; v = v->next) if (!strcasecmp(v->key, k) && !strcasecmp(v->name, n)) return v;
    return NULL;
}
static void val_name(uint32_t p, int wide, char *n, size_t cap) {
    n[0] = 0;
    if (p) { if (wide) w2utf8(p, n, cap); else snprintf(n, cap, "%s", STR(p)); }
    for (char *q = n; *q; q++) if (*q == '\t' || *q == '\n') *q = ' ';
}
/* REG_SZ data is kept as the caller wrote it: Unity uses the A functions for PlayerPrefs, always the same ones */
static uint32_t reg_query(uint32_t a, int wide) {
    char k[256], n[128];
    if (!key_name(ARG(0), k, sizeof k)) return 6;
    val_name(ARG(1), wide, n, sizeof n);
    pthread_mutex_lock(&rlock);
    reg_load();
    Val *v = find_val(k, n);
    uint32_t r = 0;
    if (!v) r = 2;
    else {
        if (ARG(3)) W32(ARG(3), v->type);
        uint32_t cap = ARG(5) ? R32(ARG(5)) : 0;
        if (ARG(5)) W32(ARG(5), v->len);
        if (ARG(4)) { if (cap < v->len) r = 234; else memcpy(HOST(ARG(4)), v->data, v->len); }   /* ERROR_MORE_DATA */
    }
    pthread_mutex_unlock(&rlock);
    return r;
}
uint32_t x_RegQueryValueExA(CPU *c, uint32_t a) { (void)c; return reg_query(a, 0); }
uint32_t x_RegQueryValueExW(CPU *c, uint32_t a) { (void)c; return reg_query(a, 1); }
static uint32_t reg_set(uint32_t a, int wide) {
    char k[256], n[128];
    if (!key_name(ARG(0), k, sizeof k)) return 6;
    val_name(ARG(1), wide, n, sizeof n);
    pthread_mutex_lock(&rlock);
    reg_load();
    Val *v = find_val(k, n);
    if (!v) {
        v = calloc(1, sizeof *v);
        snprintf(v->key, sizeof v->key, "%s", k);
        snprintf(v->name, sizeof v->name, "%s", n);
        v->next = vals;
        vals = v;
    }
    int same = v->data && v->type == ARG(3) && v->len == ARG(5) && !memcmp(v->data, HOST(ARG(4)), v->len);
    if (!same) {
        free(v->data);
        v->type = ARG(3);
        v->len = ARG(5);
        v->data = malloc(v->len + 1);
        memcpy(v->data, HOST(ARG(4)), v->len);
        reg_save();
    }
    pthread_mutex_unlock(&rlock);
    return 0;
}
uint32_t x_RegSetValueExA(CPU *c, uint32_t a) { (void)c; return reg_set(a, 0); }
uint32_t x_RegSetValueExW(CPU *c, uint32_t a) { (void)c; return reg_set(a, 1); }
static uint32_t reg_delete(uint32_t a, int wide) {
    char k[256], n[128];
    if (!key_name(ARG(0), k, sizeof k)) return 6;
    val_name(ARG(1), wide, n, sizeof n);
    uint32_t r = 2;
    pthread_mutex_lock(&rlock);
    reg_load();
    for (Val **p = &vals; *p; p = &(*p)->next)
        if (!strcasecmp((*p)->key, k) && !strcasecmp((*p)->name, n)) { Val *v = *p; *p = v->next; free(v->data); free(v); r = 0; reg_save(); break; }
    pthread_mutex_unlock(&rlock);
    return r;
}
uint32_t x_RegDeleteValueA(CPU *c, uint32_t a) { (void)c; return reg_delete(a, 0); }
uint32_t x_RegDeleteValueW(CPU *c, uint32_t a) { (void)c; return reg_delete(a, 1); }
static uint32_t delete_tree(uint32_t a) {
    char k[256];
    if (!full_key(ARG(0), ARG(1), 1, k, sizeof k)) return 6;
    size_t l = strlen(k);
    uint32_t r = 2;
    pthread_mutex_lock(&rlock);
    reg_load();
    for (Val **p = &vals; *p;) {
        Val *v = *p;
        if (!strncasecmp(v->key, k, l) && (!v->key[l] || v->key[l] == '\\')) { *p = v->next; free(v->data); free(v); r = 0; }
        else p = &v->next;
    }
    if (!r) reg_save();
    pthread_mutex_unlock(&rlock);
    return r;
}
uint32_t x_RegDeleteKeyW(CPU *c, uint32_t a) { (void)c; return delete_tree(a); }
uint32_t x_SHDeleteKeyW(CPU *c, uint32_t a) { (void)c; return delete_tree(a); }
uint32_t x_RegEnumKeyExW(CPU *c, uint32_t a) { (void)c; (void)a; return 259; }      /* ERROR_NO_MORE_ITEMS */
uint32_t x_RegEnumValueW(CPU *c, uint32_t a) { (void)c; (void)a; return 259; }

/* ---- crypto ---- */
uint32_t x_CryptAcquireContextA(CPU *c, uint32_t a) { (void)c; W32(ARG(0), 0x43525950u); return 1; }
uint32_t x_CryptAcquireContextW(CPU *c, uint32_t a) { (void)c; W32(ARG(0), 0x43525950u); return 1; }
uint32_t x_CryptReleaseContext(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t x_CryptGenRandom(CPU *c, uint32_t a) {
    uint32_t n = ARG(1), got = 0;
    (void)c;
    while (got < n) { ssize_t r = getrandom(HOST(ARG(2) + got), n - got, 0); if (r <= 0) return 0; got += (uint32_t)r; }
    return 1;
}
#define FAIL(name, err) uint32_t x_##name(CPU *c, uint32_t a) { (void)a; set_last_error(c, err); return 0; }
FAIL(CryptImportKey, 0x80090008u)
FAIL(CryptVerifySignatureA, 0x80090006u)
uint32_t x_CryptCreateHash(CPU *c, uint32_t a) {              /* provider, algorithm, key, flags, out */
    uint32_t alg = ARG(1);
    int kind = alg == 0x8003u ? 5 : alg == 0x8004u ? 1 : alg == 0x800Cu ? 256 : 0;
    if (!kind) { set_last_error(c, 0x80090008u); return 0; }
    Hash *h = malloc(sizeof *h);
    hash_init(h, kind);
    W32(ARG(4), handle_new(H_OTHER, h));
    return 1;
}
uint32_t x_CryptHashData(CPU *c, uint32_t a) {
    Hash *h = handle_get(ARG(0), H_OTHER);
    if (!h) { set_last_error(c, 6); return 0; }
    hash_add(h, HOST(ARG(1)), ARG(2));
    return 1;
}
uint32_t x_CryptGetHashParam(CPU *c, uint32_t a) {            /* hash, what, data, size, flags */
    Hash *h = handle_get(ARG(0), H_OTHER);
    if (!h) { set_last_error(c, 6); return 0; }
    uint8_t o[32];
    uint32_t n = hash_end(h, o), want = ARG(1);
    if (want == 4) { if (ARG(2)) W32(ARG(2), n); W32(ARG(3), 4); return 1; }              /* HP_HASHSIZE */
    if (want != 2) { set_last_error(c, 0x8009000Au); return 0; }                          /* HP_HASHVAL */
    if (ARG(2)) { if (R32(ARG(3)) < n) { W32(ARG(3), n); set_last_error(c, 234); return 0; } memcpy(HOST(ARG(2)), o, n); }
    W32(ARG(3), n);
    return 1;
}
uint32_t x_CryptDestroyKey(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t x_CryptDestroyHash(CPU *c, uint32_t a) { (void)c; free(handle_get(ARG(0), H_OTHER)); handle_close(ARG(0)); return 1; }

/* ---- users and tokens ---- */
uint32_t x_GetUserNameA(CPU *c, uint32_t a) {
    if (R32(ARG(1)) < 7) { W32(ARG(1), 7); set_last_error(c, 122); return 0; }
    memcpy(HOST(ARG(0)), "player", 7);
    W32(ARG(1), 7);
    return 1;
}
uint32_t x_GetUserNameW(CPU *c, uint32_t a) {
    if (R32(ARG(1)) < 7) { W32(ARG(1), 7); set_last_error(c, 122); return 0; }
    utf8_to_w("player", ARG(0), 7);
    W32(ARG(1), 7);
    return 1;
}
uint32_t x_OpenProcessToken(CPU *c, uint32_t a) { (void)c; W32(ARG(2), handle_new(H_OTHER, calloc(1, sizeof(Key)))); return 1; }
FAIL(OpenThreadToken, 1008)                                   /* ERROR_NO_TOKEN */
static void put_sid(uint32_t p) {                             /* S-1-5-21-1-2-3-1000 */
    static const uint32_t sub[5] = {21, 1, 2, 3, 1000};
    W8(p, 1); W8(p + 1, 5); W32(p + 2, 0); W8(p + 6, 0); W8(p + 7, 5);
    for (uint32_t i = 0; i < 5; i++) W32(p + 8 + 4 * i, sub[i]);
}
uint32_t x_GetTokenInformation(CPU *c, uint32_t a) {
    uint32_t cls = ARG(1), p = ARG(2), cap = ARG(3), need = cls == 1 ? 36u : cls == 25 ? 20u : 4u;
    W32(ARG(4), need);
    if (cap < need) { set_last_error(c, 122); return 0; }
    if (cls == 1) { W32(p, p + 8); W32(p + 4, 0); put_sid(p + 8); }                 /* TokenUser */
    else if (cls == 25) { W32(p, p + 8); W32(p + 4, 0x20); W8(p + 8, 1); W8(p + 9, 1); W32(p + 10, 0); W8(p + 14, 0); W8(p + 15, 16); W32(p + 16, 0x2000); }  /* integrity: medium */
    else W32(p, 0);                                           /* not elevated */
    return 1;
}
uint32_t x_GetSidSubAuthority(CPU *c, uint32_t a) { (void)c; return ARG(0) + 8u + 4u * ARG(1); }
uint32_t x_GetSidSubAuthorityCount(CPU *c, uint32_t a) { (void)c; return ARG(0) + 1u; }
uint32_t x_GetLengthSid(CPU *c, uint32_t a) { (void)c; return 8u + 4u * R8(ARG(0) + 1); }
uint32_t x_CopySid(CPU *c, uint32_t a) { (void)c; uint32_t n = 8u + 4u * R8(ARG(2) + 1); if (ARG(0) < n) return 0; memcpy(HOST(ARG(1)), HOST(ARG(2)), n); return 1; }
uint32_t x_AllocateAndInitializeSid(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = ARG(1), p = gcalloc(8 + 4 * 8);
    W8(p, 1); W8(p + 1, n); memcpy(HOST(p + 2), HOST(ARG(0)), 6);
    for (uint32_t i = 0; i < n && i < 8; i++) W32(p + 8 + 4 * i, ARG(2 + i));
    W32(ARG(10), p);
    return 1;
}
uint32_t x_FreeSid(CPU *c, uint32_t a) { (void)c; gfree(ARG(0)); return 0; }
FAIL(LookupAccountSidW, 1332)
FAIL(DuplicateToken, 5)
FAIL(CreateProcessWithLogonW, 5)
uint32_t x_ImpersonateLoggedOnUser(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t x_RevertToSelf(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t x_BuildTrusteeWithSidW(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); W32(p, 0); W32(p + 4, 0); W32(p + 8, 0); W32(p + 12, 0); W32(p + 16, ARG(1)); return 0; }
uint32_t x_GetNamedSecurityInfoW(CPU *c, uint32_t a) { (void)c; for (uint32_t i = 3; i < 8; i++) if (ARG(i)) W32(ARG(i), 0); return 0; }
uint32_t x_SetNamedSecurityInfoW(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t x_SetEntriesInAclW(CPU *c, uint32_t a) { (void)c; W32(ARG(3), gcalloc(8)); return 0; }
uint32_t x_GetEffectiveRightsFromAclW(CPU *c, uint32_t a) { (void)c; W32(ARG(2), 0x1F01FFu); return 0; }
FAIL(RegisterEventSourceA, 5)
FAIL(DeregisterEventSource, 6)
FAIL(ReportEventA, 6)
