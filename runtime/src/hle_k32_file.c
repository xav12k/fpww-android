/* kernel32 files and directories, on the host file system.
 *
 * What it does: translates Windows paths to host paths (C:\\FPWW\\... and relative paths are the game folder; any other
 * drive path, e.g. the user's AppData / Documents where saves go, lands under <data>/drive_c/), resolving every
 * component case-insensitively because the game's names and the files on disk do not always agree in case. Files are
 * host file descriptors behind handles; reads and writes are synchronous (an OVERLAPPED read is done at its offset and
 * its event is set). Also find-first/next, attributes, directories, file mappings, private profile (.ini) strings.
 * The game's folder is never written: a write inside it goes to the same relative path under <data>/game/ (the
 * original is copied there first), and later reads of that path see the copy.
 * What it does not do: share modes, locking, real asynchronous I/O, or list the copies in find-first/next.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hle.h"
#include "thread.h"

typedef struct { int fd; char path[1024]; uint32_t del; int refs; } File;   /* del: delete when closed */

static void user_root(char *out, size_t n) {
    snprintf(out, n, "%s/drive_c", g_data_dir);
}

static void mkdirs(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

/* Find `name` in directory `dir` ignoring case; writes the real name. */
static int match_ci(const char *dir, const char *name, char *real, size_t n) {
    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) return 0;
    struct dirent *e;
    int ok = 0;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, name)) { snprintf(real, n, "%s", e->d_name); ok = 1; break; }
    closedir(d);
    return ok;
}

/* Windows path (UTF-8) -> host path. Components that do not exist keep their spelling (for files being created). */
void host_path(const char *win, char *out, size_t n) {
    char rest[1024];
    const char *p = win;
    if (!strncmp(p, "\\\\?\\", 4)) p += 4;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') {
        if (!strncasecmp(p, "C:\\FPWW", 7) || !strncasecmp(p, "C:/FPWW", 7)) {
            snprintf(out, n, "%s", g_game_dir);
            p += 7;
        } else {
            user_root(out, n);
            p += 2;
        }
    } else {
        snprintf(out, n, "%s", g_game_dir);
    }
    snprintf(rest, sizeof rest, "%s", p);
    for (char *s = rest; *s; s++) if (*s == '\\') *s = '/';
    char *save = NULL;
    for (char *comp = strtok_r(rest, "/", &save); comp; comp = strtok_r(NULL, "/", &save)) {
        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) { char *sl = strrchr(out, '/'); if (sl && sl != out) *sl = 0; continue; }
        char real[256];
        size_t len = strlen(out);
        struct stat st;
        snprintf(out + len, n - len, "/%s", comp);
        if (!lstat(out, &st)) continue;                       /* the spelling is right: no directory scan */
        out[len] = 0;
        if (match_ci(out, comp, real, sizeof real)) snprintf(out + len, n - len, "/%s", real);
        else snprintf(out + len, n - len, "/%s", comp);
    }
}

/* The copy of a game-folder path under ~/.local/share/usfiv-pc/game/; 0 if `path` is not in the game folder. */
static int overlay_of(const char *path, char *out, size_t n) {
    size_t gl = strlen(g_game_dir);
    if (strncmp(path, g_game_dir, gl) || (path[gl] && path[gl] != '/')) return 0;
    snprintf(out, n, "%s/game%s", g_data_dir, path + gl);
    return 1;
}

static void path_arg(uint32_t p, int wide, char *out, size_t n) {   /* for reading: the copy if there is one */
    char win[1024], ov[1024];
    struct stat st;
    if (wide) w2utf8(p, win, sizeof win); else snprintf(win, sizeof win, "%s", STR(p));
    host_path(win, out, n);
    if (overlay_of(out, ov, sizeof ov) && !stat(ov, &st)) snprintf(out, n, "%s", ov);
}

/* For writing: game-folder paths become their copy (made from the original on first write); others are unchanged. */
static void path_arg_w(uint32_t p, int wide, char *out, size_t n) {
    char win[1024], ov[1024];
    struct stat st;
    if (wide) w2utf8(p, win, sizeof win); else snprintf(win, sizeof win, "%s", STR(p));
    host_path(win, out, n);
    if (!overlay_of(out, ov, sizeof ov)) return;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", ov);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; mkdirs(dir); }
    if (stat(ov, &st) && !stat(out, &st) && S_ISREG(st.st_mode)) {
        FILE *src = fopen(out, "rb"), *dst = fopen(ov, "wb");
        char buf[65536];
        size_t k;
        while (src && dst && (k = fread(buf, 1, sizeof buf, src)) > 0) fwrite(buf, 1, k, dst);
        if (src) fclose(src);
        if (dst) fclose(dst);
    }
    snprintf(out, n, "%s", ov);
}

static void set_errno_error(CPU *c) {
    set_last_error(c, errno == ENOENT ? 2u : errno == ENOTDIR ? 3u : errno == EEXIST ? 80u : errno == EACCES ? 5u : 31u);
}

static uint32_t create_file(CPU *c, uint32_t a, int wide) {
    char path[1024], win[600];
    uint32_t access = ARG(1), disp = ARG(4);
    if (wide) w2utf8(ARG(0), win, sizeof win); else snprintf(win, sizeof win, "%s", STR(ARG(0)));
    if (!strncmp(win, "\\\\", 2) && strncmp(win, "\\\\?\\", 4)) {   /* \\.\ devices (HID), network shares */
        usf_log("CreateFile(%s): a device\n", win);
        set_last_error(c, 2);
        return 0xFFFFFFFFu;
    }
    if (!strcasecmp(win, "CONOUT$")) return 0x14u;
    if (!strcasecmp(win, "CONIN$")) return 0x10u;
    if (access & 0x10000000u) access |= 0xC0000000u;          /* GENERIC_ALL */
    if (access & 0x6u) access |= 0x40000000u;                 /* FILE_WRITE_DATA, FILE_APPEND_DATA */
    struct stat before;
    char probe[1024];
    path_arg(ARG(0), wide, probe, sizeof probe);
    int existed = !stat(probe, &before);
    if ((access & 0x40000000u) || disp == 1 || disp == 2 || disp == 4 || disp == 5) path_arg_w(ARG(0), wide, path, sizeof path);
    else path_arg(ARG(0), wide, path, sizeof path);
    int fl = (access & 0x40000000u) ? ((access & 0x80000000u) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disp) {
    case 1: fl |= O_CREAT | O_EXCL; break;
    case 2: fl |= O_CREAT | O_TRUNC; break;
    case 4: fl |= O_CREAT; break;
    case 5: fl |= O_TRUNC; break;
    }
    if (fl & O_CREAT) { char dir[1024]; snprintf(dir, sizeof dir, "%s", path); char *s = strrchr(dir, '/'); if (s) { *s = 0; mkdirs(dir); } }
    int fd = open(path, fl, 0644);
    usf_log("CreateFile(%s) -> fd %d\n", path, fd);
    if (fd < 0) { set_errno_error(c); return 0xFFFFFFFFu; }
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && !(ARG(5) & 0x02000000u)) { close(fd); set_last_error(c, 5); return 0xFFFFFFFFu; }   /* FILE_FLAG_BACKUP_SEMANTICS opens directories */
    File *f = calloc(1, sizeof *f);
    f->fd = fd;
    snprintf(f->path, sizeof f->path, "%s", path);
    f->refs = 1;
    f->del = ARG(5) & 0x04000000u;                            /* FILE_FLAG_DELETE_ON_CLOSE */
    if ((access & 0x4u) && !(access & 0x2u) && !(ARG(1) & 0x40000000u)) lseek(fd, 0, SEEK_END);
    set_last_error(c, (disp == 4 || disp == 2) && existed ? 183u : 0u);
    return handle_new(H_FILE, f);
}
uint32_t k32_CreateFileA(CPU *c, uint32_t a) { return create_file(c, a, 0); }
uint32_t k32_CreateFileW(CPU *c, uint32_t a) { return create_file(c, a, 1); }

static File *fget(uint32_t h) { return handle_get(h, H_FILE); }

uint32_t k32_ReadFile(CPU *c, uint32_t a) {
    File *f = fget(ARG(0));
    if (!f) { set_last_error(c, 6); return 0; }
    uint32_t ov = ARG(4);
    ssize_t r = ov ? pread(f->fd, HOST(ARG(1)), ARG(2), (off_t)(R32(ov + 8) | (uint64_t)R32(ov + 12) << 32))
                   : read(f->fd, HOST(ARG(1)), ARG(2));
    if (r < 0) { set_errno_error(c); return 0; }
    if (ARG(3)) W32(ARG(3), (uint32_t)r);
    if (ov) {
        W32(ov, 0);                                            /* Internal: STATUS_SUCCESS */
        W32(ov + 4, (uint32_t)r);                              /* InternalHigh: bytes transferred */
        if (R32(ov + 16)) { uint32_t t = gmalloc(4); W32(t, R32(ov + 16)); extern uint32_t k32_SetEvent(CPU *, uint32_t); k32_SetEvent(c, t); gfree(t); }
    }
    return 1;
}

uint32_t k32_WriteFile(CPU *c, uint32_t a) {
    uint32_t h = ARG(0);
    if (h == 0x14u || h == 0x18u) {
        fwrite(HOST(ARG(1)), 1, ARG(2), stderr);
        if (ARG(3)) W32(ARG(3), ARG(2));
        return 1;
    }
    File *f = fget(h);
    if (!f) { set_last_error(c, 6); return 0; }
    uint32_t ov = ARG(4);
    ssize_t r = ov ? pwrite(f->fd, HOST(ARG(1)), ARG(2), (off_t)(R32(ov + 8) | (uint64_t)R32(ov + 12) << 32))
                   : write(f->fd, HOST(ARG(1)), ARG(2));
    if (r < 0) { set_errno_error(c); return 0; }
    if (ARG(3)) W32(ARG(3), (uint32_t)r);
    return 1;
}

uint32_t k32_WriteConsoleW(CPU *c, uint32_t a) {
    (void)c;
    char buf[4096];
    w2utf8(ARG(1), buf, sizeof buf);
    fputs(buf, stderr);
    if (ARG(3)) W32(ARG(3), ARG(2));
    return 1;
}

uint32_t k32_SetFilePointer(CPU *c, uint32_t a) {
    File *f = fget(ARG(0));
    if (!f) { set_last_error(c, 6); return 0xFFFFFFFFu; }
    int64_t off = (int32_t)ARG(1);
    if (ARG(2)) off = (int64_t)((uint64_t)R32(ARG(2)) << 32 | ARG(1));
    off_t r = lseek(f->fd, (off_t)off, ARG(3) == 0 ? SEEK_SET : ARG(3) == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { set_errno_error(c); return 0xFFFFFFFFu; }
    if (ARG(2)) W32(ARG(2), (uint32_t)((uint64_t)r >> 32));
    set_last_error(c, 0);
    return (uint32_t)r;
}

uint32_t k32_GetFileSize(CPU *c, uint32_t a) {
    File *f = fget(ARG(0));
    struct stat st;
    if (!f || fstat(f->fd, &st)) { set_last_error(c, 6); return 0xFFFFFFFFu; }
    if (ARG(1)) W32(ARG(1), (uint32_t)((uint64_t)st.st_size >> 32));
    return (uint32_t)st.st_size;
}
uint32_t k32_GetFileSizeEx(CPU *c, uint32_t a) {
    File *f = fget(ARG(0));
    struct stat st;
    if (!f || fstat(f->fd, &st)) { set_last_error(c, 6); return 0; }
    W64(ARG(1), (uint64_t)st.st_size);
    return 1;
}
uint32_t k32_GetFileType(CPU *c, uint32_t a) { (void)c; return fget(ARG(0)) ? 1u : 2u; }
uint32_t k32_FlushFileBuffers(CPU *c, uint32_t a) { (void)c; File *f = fget(ARG(0)); if (f) fsync(f->fd); return 1; }
uint32_t k32_SetEndOfFile(CPU *c, uint32_t a) {
    (void)c;
    File *f = fget(ARG(0));
    if (!f) return 0;
    return ftruncate(f->fd, lseek(f->fd, 0, SEEK_CUR)) == 0;
}
uint32_t k32_PeekNamedPipe(CPU *c, uint32_t a) { set_last_error(c, 1); (void)a; return 0; }

static uint64_t ft_of(struct timespec t) { return (uint64_t)t.tv_sec * 10000000ull + (uint64_t)t.tv_nsec / 100 + 116444736000000000ull; }

uint32_t k32_GetFileTime(CPU *c, uint32_t a) {
    (void)c;
    File *f = fget(ARG(0));
    struct stat st;
    if (!f || fstat(f->fd, &st)) return 0;
    if (ARG(1)) W64(ARG(1), ft_of(st.st_mtim));
    if (ARG(2)) W64(ARG(2), ft_of(st.st_atim));
    if (ARG(3)) W64(ARG(3), ft_of(st.st_mtim));
    return 1;
}

uint32_t k32_GetFileInformationByHandle(CPU *c, uint32_t a) {
    (void)c;
    File *f = fget(ARG(0));
    struct stat st;
    if (!f || fstat(f->fd, &st)) return 0;
    uint32_t p = ARG(1);
    memset(HOST(p), 0, 52);
    W32(p, 0x80);                                              /* FILE_ATTRIBUTE_NORMAL */
    W64(p + 4, ft_of(st.st_mtim)); W64(p + 12, ft_of(st.st_atim)); W64(p + 20, ft_of(st.st_mtim));
    W32(p + 32, (uint32_t)((uint64_t)st.st_size >> 32)); W32(p + 36, (uint32_t)st.st_size);
    W32(p + 40, 1);
    return 1;
}

static uint32_t attrs(const char *path) {
    struct stat st;
    if (stat(path, &st)) return 0xFFFFFFFFu;
    return S_ISDIR(st.st_mode) ? 0x10u : 0x80u;
}
uint32_t k32_GetFileAttributesA(CPU *c, uint32_t a) {
    char path[1024];
    path_arg(ARG(0), 0, path, sizeof path);
    uint32_t r = attrs(path);
    if (r == 0xFFFFFFFFu) set_last_error(c, 2);
    return r;
}

uint32_t k32_CreateDirectoryA(CPU *c, uint32_t a) {
    char path[1024];
    path_arg_w(ARG(0), 0, path, sizeof path);
    if (mkdir(path, 0755) && errno != EEXIST) { set_errno_error(c); return 0; }
    if (errno == EEXIST) { set_last_error(c, 183); return 0; }
    return 1;
}
uint32_t k32_CreateDirectoryW(CPU *c, uint32_t a) {
    char path[1024];
    path_arg_w(ARG(0), 1, path, sizeof path);
    errno = 0;
    if (mkdir(path, 0755)) { set_last_error(c, errno == EEXIST ? 183u : 3u); return 0; }
    return 1;
}
uint32_t x_SHCreateDirectoryExA(CPU *c, uint32_t a) {
    (void)c;
    char path[1024];
    path_arg_w(ARG(1), 0, path, sizeof path);
    mkdirs(path);
    return 0;
}
uint32_t k32_DeleteFileA(CPU *c, uint32_t a) {
    char path[1024];
    path_arg_w(ARG(0), 0, path, sizeof path);
    if (unlink(path)) { set_errno_error(c); return 0; }
    return 1;
}
uint32_t k32_MoveFileA(CPU *c, uint32_t a) {
    char p1[1024], p2[1024];
    path_arg_w(ARG(0), 0, p1, sizeof p1);
    path_arg_w(ARG(1), 0, p2, sizeof p2);
    if (rename(p1, p2)) { set_errno_error(c); return 0; }
    return 1;
}

/* ---- find first / next ---- */
typedef struct { DIR *d; char dir[1024]; char pat[256]; int wide; } Find;

static int find_next(Find *f, uint32_t out) {
    struct dirent *e;
    while ((e = readdir(f->d))) {
        char name[300];
        snprintf(name, sizeof name, "%s", e->d_name);
        if (fnmatch(f->pat, name, FNM_CASEFOLD)) continue;                   /* "*.*" matches all, see find_first */
        char full[1400];
        snprintf(full, sizeof full, "%s/%s", f->dir, e->d_name);
        struct stat st;
        if (stat(full, &st)) continue;
        uint32_t size = f->wide ? 592u : 320u;
        memset(HOST(out), 0, size);
        W32(out, S_ISDIR(st.st_mode) ? 0x10u : 0x80u);
        W64(out + 4, ft_of(st.st_mtim)); W64(out + 12, ft_of(st.st_atim)); W64(out + 20, ft_of(st.st_mtim));
        W32(out + 28, (uint32_t)((uint64_t)st.st_size >> 32)); W32(out + 32, (uint32_t)st.st_size);
        if (f->wide) utf8_to_w(name, out + 44, 260);
        else snprintf((char *)HOST(out + 44), 260, "%s", name);
        return 1;
    }
    return 0;
}

static uint32_t find_first(CPU *c, uint32_t pattern, uint32_t out, int wide) {
    char path[1024];
    path_arg(pattern, wide, path, sizeof path);
    Find *f = calloc(1, sizeof *f);
    char *sl = strrchr(path, '/');
    snprintf(f->pat, sizeof f->pat, "%s", sl ? sl + 1 : path);
    if (!strcmp(f->pat, "*.*")) strcpy(f->pat, "*");
    if (sl) *sl = 0;
    snprintf(f->dir, sizeof f->dir, "%s", sl ? (path[0] ? path : "/") : ".");
    f->wide = wide;
    f->d = opendir(f->dir);
    if (!f->d || !find_next(f, out)) {
        if (f->d) closedir(f->d);
        free(f);
        set_last_error(c, 2);
        return 0xFFFFFFFFu;
    }
    return handle_new(H_FIND, f);
}
uint32_t k32_FindFirstFileA(CPU *c, uint32_t a) { return find_first(c, ARG(0), ARG(1), 0); }
uint32_t k32_FindFirstFileExW(CPU *c, uint32_t a) { return find_first(c, ARG(0), ARG(2), 1); }
uint32_t k32_FindNextFileA(CPU *c, uint32_t a) {
    Find *f = handle_get(ARG(0), H_FIND);
    if (!f || !find_next(f, ARG(1))) { set_last_error(c, 18); return 0; }   /* ERROR_NO_MORE_FILES */
    return 1;
}
uint32_t k32_FindClose(CPU *c, uint32_t a) {
    (void)c;
    Find *f = handle_get(ARG(0), H_FIND);
    if (f) { closedir(f->d); free(f); handle_close(ARG(0)); }
    return 1;
}

/* ---- paths and directories ---- */
uint32_t k32_GetCurrentDirectoryW(CPU *c, uint32_t a) {
    (void)c;
    const char *d = "C:\\FPWW";
    uint32_t n = (uint32_t)strlen(d);
    if (ARG(0) > n) utf8_to_w(d, ARG(1), ARG(0));
    return ARG(0) > n ? n : n + 1;
}
uint32_t k32_SetCurrentDirectoryW(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

static uint32_t full_path(const char *in, char *out, size_t n) {   /* absolute, with \ and without . and .. */
    char t[1024], *save = NULL;
    if (in[0] && in[1] == ':') snprintf(t, sizeof t, "%s", in);
    else if (in[0] == '\\' || in[0] == '/') snprintf(t, sizeof t, "C:%s", in);
    else snprintf(t, sizeof t, "C:\\FPWW\\%s", in);
    size_t l = strlen(t);
    int tail = l && (t[l - 1] == '\\' || t[l - 1] == '/');
    out[0] = 0;
    for (char *p = strtok_r(t, "\\/", &save); p; p = strtok_r(NULL, "\\/", &save)) {
        if (!strcmp(p, ".")) continue;
        if (!strcmp(p, "..")) { char *b = strrchr(out, '\\'); if (b) *b = 0; continue; }
        size_t o = strlen(out);
        snprintf(out + o, n - o, "%s%s", o ? "\\" : "", p);
    }
    size_t o = strlen(out);
    if ((tail || o == 2) && o + 1 < n) strcpy(out + o, "\\");
    return (uint32_t)strlen(out);
}
uint32_t k32_GetFullPathNameA(CPU *c, uint32_t a) {
    (void)c;
    char out[1024];
    uint32_t n = full_path(STR(ARG(0)), out, sizeof out);
    if (ARG(1) <= n) return n + 1;
    memcpy(HOST(ARG(2)), out, n + 1);
    if (ARG(3)) { char *s = strrchr(out, '\\'); W32(ARG(3), s ? ARG(2) + (uint32_t)(s + 1 - out) : 0); }
    return n;
}
uint32_t k32_GetFullPathNameW(CPU *c, uint32_t a) {
    (void)c;
    char in[1024], out[1024];
    w2utf8(ARG(0), in, sizeof in);
    uint32_t n = full_path(in, out, sizeof out);
    if (ARG(1) <= n) return n + 1;
    utf8_to_w(out, ARG(2), ARG(1));
    if (ARG(3)) { char *s = strrchr(out, '\\'); W32(ARG(3), s ? ARG(2) + 2u * (uint32_t)(s + 1 - out) : 0); }
    return n;
}
uint32_t k32_GetDriveTypeW(CPU *c, uint32_t a) { (void)c; (void)a; return 3; }   /* DRIVE_FIXED */
uint32_t k32_GetDiskFreeSpaceExW(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(1)) W64(ARG(1), 100ull << 30);
    if (ARG(2)) W64(ARG(2), 200ull << 30);
    if (ARG(3)) W64(ARG(3), 100ull << 30);
    return 1;
}

/* SHGetFolderPathA: every special folder is a directory under the user root (saves, settings). */
uint32_t x_SHGetFolderPathA(CPU *c, uint32_t a) {
    (void)c;
    const char *p;
    switch (ARG(1) & 0xFF) {
    case 0x05: p = "C:\\Users\\player\\Documents"; break;                 /* CSIDL_PERSONAL */
    case 0x1A: p = "C:\\Users\\player\\AppData\\Roaming"; break;          /* CSIDL_APPDATA */
    case 0x1C: p = "C:\\Users\\player\\AppData\\Local"; break;            /* CSIDL_LOCAL_APPDATA */
    case 0x23: p = "C:\\ProgramData"; break;                              /* CSIDL_COMMON_APPDATA */
    default: p = "C:\\Users\\player"; break;
    }
    snprintf((char *)HOST(ARG(4)), 260, "%s", p);
    char host[1024];
    host_path(p, host, sizeof host);
    mkdirs(host);
    return 0;
}

/* ---- private profile strings (.ini) ---- */
uint32_t k32_GetPrivateProfileStringA(CPU *c, uint32_t a) {
    (void)c;
    char path[1024], line[1024], sect[256] = "";
    path_arg(ARG(5), 0, path, sizeof path);
    const char *want_s = STR(ARG(0)), *want_k = ARG(1) ? STR(ARG(1)) : NULL, *def = ARG(2) ? STR(ARG(2)) : "";
    char val[1024];
    snprintf(val, sizeof val, "%s", def);
    FILE *f = fopen(path, "r");
    if (f && want_k) {
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] == '[') { char *e = strchr(line, ']'); if (e) *e = 0; snprintf(sect, sizeof sect, "%s", line + 1); continue; }
            char *eq = strchr(line, '=');
            if (!eq || strcasecmp(sect, want_s)) continue;
            *eq = 0;
            if (!strcasecmp(line, want_k)) { snprintf(val, sizeof val, "%s", eq + 1); break; }
        }
    }
    if (f) fclose(f);
    usf_log("GetPrivateProfileString [%s] %s (%s) -> \"%s\"\n", want_s, want_k ? want_k : "(all)", path, val);
    uint32_t n = (uint32_t)strlen(val);
    if (ARG(4) == 0) return 0;
    if (n >= ARG(4)) n = ARG(4) - 1;
    memcpy(HOST(ARG(3)), val, n);
    W8(ARG(3) + n, 0);
    return n;
}

/* Rewrites the .ini with [section] key=value set (NULL key: section removed; NULL value: key removed). */
uint32_t k32_WritePrivateProfileStringA(CPU *c, uint32_t a) {
    (void)c;
    char path[1024], line[1024], sect[256] = "";
    path_arg_w(ARG(3), 0, path, sizeof path);
    const char *ws = STR(ARG(0)), *wk = ARG(1) ? STR(ARG(1)) : NULL, *wv = ARG(2) ? STR(ARG(2)) : NULL;
    static char out[1 << 16];
    size_t o = 0;
    int in_sect = 0, done = 0, seen_sect = 0;
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        char t[1024];
        snprintf(t, sizeof t, "%s", line);
        t[strcspn(t, "\r\n")] = 0;
        if (t[0] == '[') {
            if (in_sect && !done && wk && wv) { o += (size_t)snprintf(out + o, sizeof out - o, "%s=%s\r\n", wk, wv); done = 1; }
            snprintf(sect, sizeof sect, "%s", t + 1);
            char *e = strchr(sect, ']'); if (e) *e = 0;
            if (!e) { size_t l = strlen(t); if (l + 1 < sizeof t) { t[l] = ']'; t[l + 1] = 0; } }   /* files written before the fix */
            in_sect = !strcasecmp(sect, ws);
            seen_sect |= in_sect;
            if (in_sect && !wk) continue;
        } else if (in_sect) {
            if (!wk) continue;
            char *eq = strchr(t, '=');
            if (eq && (size_t)(eq - t) == strlen(wk) && !strncasecmp(t, wk, strlen(wk))) {
                if (wv && !done) o += (size_t)snprintf(out + o, sizeof out - o, "%s=%s\r\n", wk, wv);
                done = 1;
                continue;
            }
        }
        o += (size_t)snprintf(out + o, sizeof out - o, "%s\r\n", t);
        if (o > sizeof out - 2048) break;
    }
    if (f) fclose(f);
    if (wk && wv && !done) {
        if (!seen_sect) o += (size_t)snprintf(out + o, sizeof out - o, "[%s]\r\n", ws);
        else if (in_sect) { /* section was last: append below it */ }
        o += (size_t)snprintf(out + o, sizeof out - o, "%s=%s\r\n", wk, wv);
    }
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; mkdirs(dir); }
    f = fopen(path, "w");
    if (!f) return 0;
    fwrite(out, 1, o, f);
    fclose(f);
    return 1;
}

/* Called by CloseHandle: closes the host file behind a file or find handle. 1 if it was one. */
int file_close_handle(uint32_t h) {
    File *f = fget(h);
    if (!f) return 0;
    handle_close(h);
    if (__atomic_sub_fetch(&f->refs, 1, __ATOMIC_SEQ_CST) > 0) return 1;
    close(f->fd);
    if (f->del) unlink(f->path);
    free(f);
    return 1;
}
uint32_t file_dup(uint32_t h);
uint32_t file_dup(uint32_t h) {
    File *f = fget(h);
    if (!f) return h == 0x10u || h == 0x14u || h == 0x18u ? h : 0;
    __atomic_add_fetch(&f->refs, 1, __ATOMIC_SEQ_CST);
    return handle_new(H_FILE, f);
}
int file_host_fd(uint32_t h);
int file_host_fd(uint32_t h) { File *f = fget(h); return f ? f->fd : -1; }

/* ---- the W and Ex versions Unity and Mono use ---- */
uint32_t k32_GetFileAttributesW(CPU *c, uint32_t a) {
    char path[1024];
    path_arg(ARG(0), 1, path, sizeof path);
    uint32_t r = attrs(path);
    if (r == 0xFFFFFFFFu) set_errno_error(c);
    return r;
}
uint32_t k32_SetFileAttributesW(CPU *c, uint32_t a) { return k32_GetFileAttributesW(c, a) != 0xFFFFFFFFu; }
uint32_t k32_GetFileAttributesExW(CPU *c, uint32_t a) {
    char path[1024];
    struct stat st;
    path_arg(ARG(0), 1, path, sizeof path);
    if (stat(path, &st)) { set_errno_error(c); return 0; }
    uint32_t p = ARG(2);
    W32(p, S_ISDIR(st.st_mode) ? 0x10u : 0x80u);
    W64(p + 4, ft_of(st.st_mtim)); W64(p + 12, ft_of(st.st_atim)); W64(p + 20, ft_of(st.st_mtim));
    W32(p + 28, (uint32_t)((uint64_t)st.st_size >> 32)); W32(p + 32, (uint32_t)st.st_size);
    return 1;
}
uint32_t k32_DeleteFileW(CPU *c, uint32_t a) {
    char path[1024], ov[1024];
    path_arg(ARG(0), 1, path, sizeof path);
    if (overlay_of(path, ov, sizeof ov)) { set_last_error(c, 5); return 0; }   /* the game's own files stay */
    if (unlink(path)) { set_errno_error(c); return 0; }
    return 1;
}
uint32_t k32_RemoveDirectoryW(CPU *c, uint32_t a) {
    char path[1024];
    path_arg_w(ARG(0), 1, path, sizeof path);
    if (rmdir(path)) { set_last_error(c, errno == ENOTEMPTY ? 145u : errno == ENOENT ? 2u : 5u); return 0; }
    return 1;
}
static int copy_file(const char *from, const char *to) {
    FILE *s = fopen(from, "rb"), *d = s ? fopen(to, "wb") : NULL;
    char buf[65536];
    size_t k;
    while (s && d && (k = fread(buf, 1, sizeof buf, s)) > 0) if (fwrite(buf, 1, k, d) != k) break;
    int ok = s && d && !ferror(s) && !ferror(d);
    if (s) fclose(s);
    if (d) fclose(d);
    return ok;
}
static uint32_t move_file(CPU *c, uint32_t from, uint32_t to, int replace) {
    char p1[1024], p2[1024], ov[1024];
    struct stat st;
    path_arg(from, 1, p1, sizeof p1);
    path_arg_w(to, 1, p2, sizeof p2);
    if (stat(p1, &st)) { set_last_error(c, 2); return 0; }
    if (!replace && !stat(p2, &st) && strcmp(p1, p2)) { set_last_error(c, 183); return 0; }
    if (overlay_of(p1, ov, sizeof ov)) { if (copy_file(p1, p2)) return 1; set_last_error(c, 5); return 0; }
    if (!rename(p1, p2)) return 1;
    if (errno == EXDEV && copy_file(p1, p2)) { unlink(p1); return 1; }
    set_errno_error(c);
    return 0;
}
uint32_t k32_MoveFileW(CPU *c, uint32_t a) { return move_file(c, ARG(0), ARG(1), 0); }
uint32_t k32_MoveFileExW(CPU *c, uint32_t a) { return ARG(1) ? move_file(c, ARG(0), ARG(1), ARG(2) & 1u) : 1u; }
uint32_t k32_ReplaceFileW(CPU *c, uint32_t a) {              /* (replaced, replacement, backup, ...) */
    if (ARG(2)) move_file(c, ARG(0), ARG(2), 1);
    return move_file(c, ARG(1), ARG(0), 1);
}
uint32_t k32_CopyFileW(CPU *c, uint32_t a) {
    char p1[1024], p2[1024];
    struct stat st;
    path_arg(ARG(0), 1, p1, sizeof p1);
    path_arg_w(ARG(1), 1, p2, sizeof p2);
    if (stat(p1, &st)) { set_last_error(c, 2); return 0; }
    if (ARG(2) && !stat(p2, &st)) { set_last_error(c, 80); return 0; }
    if (!copy_file(p1, p2)) { set_last_error(c, 5); return 0; }
    return 1;
}
uint32_t k32_FindFirstFileW(CPU *c, uint32_t a) { return find_first(c, ARG(0), ARG(1), 1); }
uint32_t k32_FindFirstFileExA(CPU *c, uint32_t a) { return find_first(c, ARG(0), ARG(2), 0); }
uint32_t k32_FindNextFileW(CPU *c, uint32_t a) { return k32_FindNextFileA(c, a); }   /* the handle knows which */
uint32_t k32_SetFilePointerEx(CPU *c, uint32_t a) {
    File *f = fget(ARG(0));
    if (!f) { set_last_error(c, 6); return 0; }
    off_t r = lseek(f->fd, (off_t)(int64_t)((uint64_t)ARG(2) << 32 | ARG(1)), ARG(4) == 0 ? SEEK_SET : ARG(4) == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { set_last_error(c, 131); return 0; }          /* ERROR_NEGATIVE_SEEK */
    if (ARG(3)) W64(ARG(3), (uint64_t)r);
    return 1;
}
uint32_t k32_SetFileTime(CPU *c, uint32_t a) {
    (void)c;
    File *f = fget(ARG(0));
    if (!f) return 0;
    struct timespec t[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
    for (int i = 0; i < 2; i++) {
        uint32_t p = ARG(2 + (uint32_t)i);
        if (!p) continue;
        uint64_t v = R64(p) - 116444736000000000ull;
        t[i].tv_sec = (time_t)(v / 10000000ull); t[i].tv_nsec = (long)(v % 10000000ull) * 100;
    }
    futimens(f->fd, t);
    return 1;
}
uint32_t k32_GetTempFileNameW(CPU *c, uint32_t a) {
    char dir[600], pre[64], out[800], host[1024];
    static uint32_t n = 1;
    w2utf8(ARG(0), dir, sizeof dir);
    w2utf8(ARG(1), pre, sizeof pre);
    size_t l = strlen(dir);
    uint32_t u = ARG(2) ? ARG(2) & 0xFFFFu : __atomic_fetch_add(&n, 1, __ATOMIC_SEQ_CST) + ((uint32_t)getpid() << 4 & 0xF000u);
    snprintf(out, sizeof out, "%s%s%.3s%X.tmp", dir, l && dir[l - 1] == '\\' ? "" : "\\", pre, u);
    utf8_to_w(out, ARG(3), 260);
    (void)c;
    if (!ARG(2)) {
        path_arg_w(ARG(3), 1, host, sizeof host);
        char d[1024];
        snprintf(d, sizeof d, "%s", host);
        char *s = strrchr(d, '/');
        if (s) { *s = 0; mkdirs(d); }
        int fd = open(host, O_CREAT | O_WRONLY, 0644);
        if (fd >= 0) close(fd);
    }
    return u;
}
uint32_t k32_GetCurrentDirectoryA(CPU *c, uint32_t a) {
    (void)c;
    static const char d[] = "C:\\FPWW";
    if (ARG(0) < sizeof d) return (uint32_t)sizeof d;
    memcpy(HOST(ARG(1)), d, sizeof d);
    return (uint32_t)sizeof d - 1;
}
uint32_t k32_GetDriveTypeA(CPU *c, uint32_t a) { (void)c; (void)a; return 3; }
uint32_t k32_GetDiskFreeSpaceExA(CPU *c, uint32_t a) { return k32_GetDiskFreeSpaceExW(c, a); }
uint32_t k32_GetLogicalDrives(CPU *c, uint32_t a) { (void)c; (void)a; return 4; }
uint32_t k32_GetLogicalDriveStringsW(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) >= 5) { utf8_to_w("C:\\", ARG(1), 4); W16(ARG(1) + 8, 0); }
    return 4;
}
uint32_t k32_GetVolumeInformationW(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(1) && ARG(2)) utf8_to_w("ANDROID", ARG(1), ARG(2));
    if (ARG(3)) W32(ARG(3), 0x46505757u);
    if (ARG(4)) W32(ARG(4), 255);
    if (ARG(5)) W32(ARG(5), 0x7u);
    if (ARG(6) && ARG(7)) utf8_to_w("NTFS", ARG(6), ARG(7));
    return 1;
}
uint32_t k32_LockFile(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_UnlockFile(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_CreatePipe(CPU *c, uint32_t a) { (void)a; set_last_error(c, 50); return 0; }
uint32_t k32_GetOverlappedResult(CPU *c, uint32_t a) {        /* every transfer was finished by ReadFile / WriteFile */
    (void)c;
    if (ARG(2)) W32(ARG(2), R32(ARG(1) + 4));
    return 1;
}
uint32_t k32_CancelIo(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

uint32_t x_PathFileExistsW(CPU *c, uint32_t a) { return k32_GetFileAttributesW(c, a) != 0xFFFFFFFFu; }
uint32_t x_SHGetFolderPathW(CPU *c, uint32_t a) {
    uint32_t tmp = gmalloc(260), args = gmalloc(20), wide = ARG(4);
    for (uint32_t i = 0; i < 4; i++) W32(args + 4 * i, ARG(i));
    W32(args + 16, tmp);
    uint32_t r = x_SHGetFolderPathA(c, args);
    utf8_to_w(STR(tmp), wide, 260);
    gfree(tmp); gfree(args);
    return r;
}

/* ---- file mappings: the view is a copy (written back when it is unmapped and was opened for writing) ---- */
typedef struct { int fd; uint64_t size; int write; } Mapping;
typedef struct View { uint32_t at, len; uint64_t off; int fd; struct View *next; } View;
static View *views;
uint32_t gregion(uint32_t want, uint32_t size, int commit, uint8_t prot, uint32_t type);
static uint32_t create_mapping(CPU *c, uint32_t a) {
    File *f = ARG(0) == 0xFFFFFFFFu ? NULL : fget(ARG(0));
    if (ARG(0) != 0xFFFFFFFFu && !f) { set_last_error(c, 6); return 0; }
    Mapping *m = calloc(1, sizeof *m);
    struct stat st;
    m->fd = f ? dup(f->fd) : -1;
    m->size = (uint64_t)ARG(3) << 32 | ARG(4);
    if (f && !m->size && !fstat(f->fd, &st)) m->size = (uint64_t)st.st_size;
    m->write = (ARG(2) & 0x44u) != 0;
    set_last_error(c, 0);
    return handle_new(H_OTHER, m);
}
uint32_t k32_CreateFileMappingA(CPU *c, uint32_t a) { return create_mapping(c, a); }
uint32_t k32_CreateFileMappingW(CPU *c, uint32_t a) { return create_mapping(c, a); }
uint32_t k32_MapViewOfFile(CPU *c, uint32_t a) {
    Mapping *m = handle_get(ARG(0), H_OTHER);
    if (!m) { set_last_error(c, 6); return 0; }
    uint64_t off = (uint64_t)ARG(2) << 32 | ARG(3);
    uint32_t len = ARG(4) ? ARG(4) : (uint32_t)(m->size - off);
    uint32_t at = len ? gregion(0, len, 1, 4, 0x40000u) : 0;
    if (!at) { set_last_error(c, 8); return 0; }
    for (uint32_t got = 0; m->fd >= 0 && got < len;) {
        ssize_t r = pread(m->fd, HOST(at + got), len - got, (off_t)(off + got));
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    if (m->fd >= 0 && m->write && (ARG(1) & 2u)) {
        View *v = calloc(1, sizeof *v);
        v->at = at; v->len = len; v->off = off; v->fd = dup(m->fd);
        pthread_mutex_lock(&g_wlock); v->next = views; views = v; pthread_mutex_unlock(&g_wlock);
    }
    return at;
}
uint32_t k32_UnmapViewOfFile(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&g_wlock);
    View **p = &views, *v = NULL;
    for (; *p; p = &(*p)->next) if ((*p)->at == ARG(0)) { v = *p; *p = v->next; break; }
    pthread_mutex_unlock(&g_wlock);
    if (v) { ssize_t r = pwrite(v->fd, HOST(v->at), v->len, (off_t)v->off); (void)r; close(v->fd); free(v); }
    gpages_free(ARG(0));
    return 1;
}
