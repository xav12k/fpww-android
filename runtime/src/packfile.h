/* Game files stored compressed (packfile.c): `name.usz` read as `name`. */
#pragma once
#include <stddef.h>
#include <stdint.h>

int pack_find(const char *path, char *out, size_t n);   /* path + ".usz" exists (any case): 1, its host path in out */
uint64_t pack_size(const char *usz);                     /* the uncompressed size */
int pack_open(const char *path);                         /* the missing `path` inflated in memory: an fd, or -1 */
int pack_entry_name(const char *name, char *out, size_t n);   /* a directory entry without ".usz" (1 if it had it) */
