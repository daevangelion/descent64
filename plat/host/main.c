/* SPDX-License-Identifier: MIT */
/* Host driver: runs unit tests and full 4MB/8MB selftest against cooked descent64.pack. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "d64/fixed.h"
#include "d64/mem.h"
#include "d64/res.h"
#include "engine/core/app.h"
#include "engine/core/fmt.h"
#include "engine/core/sys.h"

extern void host_set_pack_path(const char *path);
extern void host_set_shot_dir(const char *dir);

static void run_unit_checks(void)
{
    /* Fixed-point trig & vector checks. */
    if (d64_sin(0) != 0 || d64_cos(0) != 65536 || d64_sin(16384) != 65536)
        sys_error("unit: trig check failed");
    if (d64_isqrt64(144u) != 12u || d64_fix_sqrt(D64_I2F(9)) != D64_I2F(3))
        sys_error("unit: sqrt check failed");

    d64_mat3 m;
    d64_mat3_identity(&m);
    d64_mat3_rotate_local(&m, 1024, 2048, -512);
    d64_fix l = d64_vec3_len(m.f);
    if (l < 65000 || l > 66000)
        sys_error("unit: mat3 orthonormalize failed (%ld)", (long)l);

    /* Integer formatter check. */
    char buf[64];
    d64_snprintf(buf, sizeof(buf), "x=%d hex=%04X str=%s", -42, 0x1a2bu, "D64");
    if (strcmp(buf, "x=-42 hex=1A2B str=D64") != 0)
        sys_error("unit: snprintf mismatch '%s'", buf);

    /* CRC32 standard check ("123456789" -> 0xCBF43926). */
    uint32_t c = d64_crc32(0u, (const uint8_t *)"123456789", 9u);
    if (c != 0xcbf43926u)
        sys_error("unit: crc32 mismatch %08lx", (unsigned long)c);

    printf("unit: core fixed-point/fmt/crc32 PASS\n");
}

int main(int argc, char **argv)
{
    const char *pack_path = NULL;
    const char *shot_dir = NULL;
    int selftest = 0;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--selftest")) {
            selftest = 1;
        } else if (!strcmp(argv[i], "--pack") && i + 1 < argc) {
            pack_path = argv[++i];
        } else if (!strcmp(argv[i], "--shots") && i + 1 < argc) {
            shot_dir = argv[++i];
        }
    }

    run_unit_checks();

    if (!pack_path) {
        fprintf(stderr, "usage: d64-host --pack FILE [--selftest] [--shots DIR]\n");
        return 2;
    }

    sys_memory_boot();
    d64_gpu_init();
    host_set_pack_path(pack_path);
    if (shot_dir)
        host_set_shot_dir(shot_dir);

    d64_app_run(selftest);
    return 0;
}
