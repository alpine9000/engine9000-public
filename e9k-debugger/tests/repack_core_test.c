#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "debugger.h"
#include "e9ui.h"
#include "libretro_host.h"
#include "target.h"

static unsigned repack_core_test_readyCount;
static unsigned repack_core_test_loadCount;
static int repack_core_test_enabled;

static void
repack_core_test_ready(void)
{
    repack_core_test_readyCount++;
}

static void
repack_core_test_load(int enabled)
{
    repack_core_test_loadCount++;
    repack_core_test_enabled = enabled;
}

int
main(int argc, char **argv)
{
    assert(argc == 4);
    target_ctor();
    target = target_getByIndex(TARGET_AMIGA);
    e9ui = &_e9ui;
    char uae[PATH_MAX];
    char rom[PATH_MAX];
    assert(debugger_platform_pathJoin(uae, sizeof(uae), argv[3], "marker.uae"));
    assert(debugger_platform_pathJoin(rom, sizeof(rom), argv[2], "kick34005.A500"));
    FILE *file = fopen(uae, "wb");
    assert(file);
    assert(fprintf(file, "puae_model=A500\nkickstart_rom_file=%s\n", rom) > 0);
    assert(fclose(file) == 0);
    assert(libretro_host_start(argv[1], uae, argv[2], argv[3]));
    assert(libretro_host_amiga_setRepackReadyCallback(repack_core_test_ready));
    assert(libretro_host_amiga_setDebugSmokeControlCallback(repack_core_test_load));
    for (size_t size = 1; size <= 4; size *= 2) {
        assert(libretro_host_debugWriteMemory(0xFC0030, 1, size));
    }
    assert(repack_core_test_readyCount == 3);
    assert(repack_core_test_loadCount == 0);
    assert(libretro_host_debugWriteMemory(0xFC0028, 0, 1));
    assert(repack_core_test_loadCount == 1 && !repack_core_test_enabled);
    assert(libretro_host_debugWriteMemory(0xFC0028, 1, 1));
    assert(repack_core_test_loadCount == 2 && repack_core_test_enabled);
    assert(repack_core_test_readyCount == 3);
    libretro_host_shutdown();
    puts("repack_core_test: passed");
    return 0;
}
