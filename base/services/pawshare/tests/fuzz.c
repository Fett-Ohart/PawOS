/* PROJECT: PawOS sharing. LICENSE: GPL-2.0-or-later. PURPOSE: Broken messages for the server (libFuzzer).
 * -DINSIDE: from somebody with the password, else from a stranger. */
#include "folder.h"
#include <time.h>
typedef struct { const uint8_t *p; size_t left; uint32_t seed; } food;
static int z_in(void *me, void *to, size_t n) { food *f = me; if (n > f->left) return -1; memcpy(to, f->p, n); f->p += n; f->left -= n; return 0; }
static int z_out(void *me, const void *p, size_t n) { static volatile uint8_t x; const uint8_t *b = p; while (n--) x ^= *b++; return 0; }
static void z_random(void *me, void *to, size_t n) { memset(to, 7, n); }
static uint64_t z_now(void *me) { return 134100000000000000ull; }
int LLVMFuzzerInitialize(int *c, char ***v) { static char t[] = "/dev/shm/pawfuzzXXXXXX"; Folder = mkdtemp(t); return 0; }
int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n) {
    static const ps_host host = { z_in, z_out, z_random, z_now, FILE_SIDE };
    static const ps_config config = { &host, "PawOS test guid", { 'P', 'A', 'W' } };
    static unsigned turn; char cmd[200]; food f = { p, n, 1 };
#ifdef INSIDE
    if (!(turn++ % 5000)) { sprintf(cmd, "rm -rf %s/*; mkdir %s/sub; echo hello > %s/a.txt", Folder, Folder, Folder); if (system(cmd)) return 0; }
    ps_serve_inside(&config, &f);
#else
    ps_serve(&config, &f);
#endif
    return 0;
}
