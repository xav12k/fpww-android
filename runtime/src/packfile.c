/* Game files stored compressed: `name.usz` (gzip of `name`) read as `name`.
 *
 * Why: the phone package (tools/pack_game.py) stores every file that compresses well (the characters' models and
 * textures: about half their size) gzipped, so the game takes under 6 GB on the phone; sound, stages and movies,
 * which do not compress, stay as they are.
 * What it does: when the game opens a file that is missing and `name.usz` is there (same folder, any case), the file
 * is inflated into an anonymous in-memory file (memfd) and that descriptor is returned: reads, seeks and sizes work
 * unchanged, and the memory goes when the game closes the file. GetFileAttributes and FindFirstFile see `name`,
 * with its real size (the gzip trailer).
 * What it does not do: writing (the game never writes its data files), files of 4 GiB or more.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <zlib.h>

#include "packfile.h"

/* `path` + ".usz" if it exists (the last component matched in any case): 1 and its host path in out */
int pack_find(const char *path, char *out, size_t n) {
    struct stat st;
    snprintf(out, n, "%s.usz", path);
    if (!stat(out, &st)) return 1;
    const char *sl = strrchr(path, '/');
    if (!sl) return 0;
    char dir[1024], want[300];
    snprintf(dir, sizeof dir, "%.*s", (int)(sl - path), path);
    snprintf(want, sizeof want, "%s.usz", sl + 1);
    DIR *d = opendir(dir[0] ? dir : "/");
    if (!d) return 0;
    struct dirent *e;
    int ok = 0;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, want)) { snprintf(out, n, "%s/%s", dir, e->d_name); ok = 1; break; }
    closedir(d);
    return ok;
}

/* the uncompressed size: the gzip trailer's last 4 bytes */
uint64_t pack_size(const char *usz) {
    FILE *f = fopen(usz, "rb");
    if (!f) return 0;
    uint8_t b[4] = {0};
    if (fseek(f, -4, SEEK_END) || fread(b, 1, 4, f) != 4) { fclose(f); return 0; }
    fclose(f);
    return (uint64_t)b[0] | (uint64_t)b[1] << 8 | (uint64_t)b[2] << 16 | (uint64_t)b[3] << 24;
}

static int mem_file(void) {
#ifdef SYS_memfd_create
    int fd = (int)syscall(SYS_memfd_create, "usf-pack", 0);
    if (fd >= 0) return fd;
#endif
    FILE *t = tmpfile();                                         /* (no memfd: a deleted temporary file) */
    return t ? dup(fileno(t)) : -1;
}

/* the file `path` (missing) inflated from `path.usz`: a descriptor at offset 0, or -1 */
int pack_open(const char *path) {
    char usz[1100];
    if (!pack_find(path, usz, sizeof usz)) return -1;
    gzFile g = gzopen(usz, "rb");
    if (!g) return -1;
    gzbuffer(g, 1 << 17);
    int fd = mem_file();
    if (fd < 0) { gzclose(g); return -1; }
    static __thread char buf[1 << 18];
    int k;
    while ((k = gzread(g, buf, sizeof buf)) > 0) {
        for (int w = 0; w < k;) {
            ssize_t r = write(fd, buf + w, (size_t)(k - w));
            if (r <= 0) { close(fd); gzclose(g); return -1; }
            w += (int)r;
        }
    }
    gzclose(g);
    if (k < 0) { close(fd); return -1; }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

/* a directory entry's name as the game sees it: without ".usz" (1 if it was a packed file) */
int pack_entry_name(const char *name, char *out, size_t n) {
    size_t l = strlen(name);
    if (l > 4 && !strcasecmp(name + l - 4, ".usz")) { snprintf(out, n, "%.*s", (int)(l - 4), name); return 1; }
    snprintf(out, n, "%s", name);
    return 0;
}
