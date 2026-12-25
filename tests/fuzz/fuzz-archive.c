/* fuzz-archive.c — libFuzzer entry for whole .pp files: header, geometry, size
 * table, payloads, tail. Runs the reader of the command line tool itself. */
#include <stdio.h>
#define fprintf(...) ((void)0)      /* pp explains every refusal at length */
#define main pp_main
#include "../../src/pp_main.c"
#undef main
#include <unistd.h>

static char path[64];

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    lz_init(); vid_init(); bm_init();
    snprintf(path, sizeof path, "/dev/shm/pp-fuzz-%ld", (long)getpid());
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    /* large blocks are legal and slow; the other limits are the reader's job */
    if (size >= HDR_SIZE && (get_u64(data + 8) > 1 << 17 || get_u32(data + 20) > 1 << 20)) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) abort();
    fwrite(data, 1, size, f);
    fclose(f);
    read_archive(path, NULL, NULL, 1, 1, "t");
    remove(path);
    return 0;
}
