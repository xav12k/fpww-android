/* Translator test: runs runtime/src/vk/sm3.c on every dumped shader (private/shaders/<name>.bin, written by the runtime
 * with USF_SHADER_DUMP) and writes the GLSL next to it (.vert / .frag) for glslangValidator. Prints failures.
 * build: clang -O1 -o private/sm3_test tools/sm3_test.c runtime/src/vk/sm3.c
 * usage: private/sm3_test private/shaders/<name>.bin ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/src/vk/sm3.h"

int main(int argc, char **argv) {
    int ok = 0, bad = 0;
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) continue;
        static uint32_t buf[1 << 16];
        size_t n = fread(buf, 4, 1 << 16, f);
        fclose(f);
        Sm3Shader s;
        if (sm3_translate(buf, (uint32_t)n, &s)) { printf("FAIL %s: %s\n", argv[i], s.error); bad++; continue; }
        char out[600];
        snprintf(out, sizeof out, "%.*s.%s", (int)(strlen(argv[i]) - 4), argv[i], s.is_ps ? "frag" : "vert");
        f = fopen(out, "w");
        fputs(s.glsl, f);
        fclose(f);
        free(s.glsl);
        ok++;
    }
    printf("translated %d, failed %d\n", ok, bad);
    return 0;
}
