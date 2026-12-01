#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "debugger.h"
#include "config.h"
#include "e9ui.h"
#include "input_record.h"
#include "libretro_host.h"
#include "libretro_host_internal.h"
#include "repack.h"
#include "target.h"

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "deps/miniz/miniz.h"

static unsigned repack_test_resetCount;

static void
repack_test_resetCore(void)
{
    ++repack_test_resetCount;
}

static void
repack_test_write(const char *path, const char *data)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(data, 1, strlen(data), file) == strlen(data));
    assert(fclose(file) == 0);
}

static void
repack_test_localPath(char *out, size_t capacity, const char *utf8)
{
#ifdef _WIN32
    WCHAR wide[PATH_MAX];
    assert(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, PATH_MAX));
    assert(WideCharToMultiByte(CP_ACP, 0, wide, -1, out, (int)capacity, NULL, NULL));
#else
    assert(strlen(utf8) < capacity);
    strcpy(out, utf8);
#endif
}

static char *
repack_test_extract(mz_zip_archive *zip, const char *name)
{
    size_t size = 0;
    void *data = mz_zip_reader_extract_file_to_heap(zip, name, &size, 0);
    assert(data);
    char *text = malloc(size + 1);
    assert(text);
    memcpy(text, data, size);
    text[size] = '\0';
    mz_free(data);
    return text;
}

static void
repack_test_syncInputs(void)
{
    const char *data;
    size_t size;
    input_record_setRecordPath("sync-smoke.inputs");
    assert(input_record_init());
    input_record_recordJoypad(7, 0, 8, 1);
    assert(input_record_repackGameReady(100));
    debugger.frameCounter = 100;
    libretro_host.inputMask[0] = 1u << 2;
    input_record_captureSessionInputs();
    libretro_host.inputMask[0] = 0;
    input_record_recordJoypad(101, 0, 0, 1);
    input_record_repackLoadState(0, 102);
    input_record_recordJoypad(103, 0, 0, 0);
    input_record_recordKey(106, 97, 97, 0, 1);
    assert(!input_record_getSessionData(&data, &size));
    input_record_repackLoadState(1, 1000);
    input_record_recordJoypad(1002, 0, 8, 1);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_REPACK_INPUT_V3\nR 0 F 1 S\nR 0 F 1 J 0 2 1\nR 0 F 1 J 0 0 1\n"
                         "R 1 F 1 J 0 0 0\nR 1 F 1 K 97 97 0 1\nR 1 F 2 J 0 8 1\n"));
    assert(input_record_getSessionFrame(1002) == 4);
    repack_test_write("synchronized.inputs", data);
    input_record_shutdown();
    FILE *smoke = fopen("sync-smoke.inputs", "r");
    assert(smoke);
    char smokeData[512] = {0};
    assert(fread(smokeData, 1, sizeof(smokeData) - 1, smoke) > 0);
    assert(fclose(smoke) == 0);
    assert(!strcmp(smokeData, "E9K_INPUT_V1\nF 7 J 0 8 1\nF 101 J 0 0 1\n"
                              "F 103 J 0 0 0\nF 106 K 97 97 0 1\nF 1002 J 0 8 1\n"));
    for (unsigned run = 0; run < 2; ++run) {
        uint64_t ready = run ? 10 : 900;
        uint64_t resume = run ? 15 : 2000;
        input_record_setPlaybackPath("synchronized.inputs");
        assert(input_record_init());
        assert(input_record_repackIsPlayback());
        input_record_applyFrame(ready - 1);
        assert(libretro_host.inputMask[0] == 0);
        assert(input_record_repackGameReady(ready));
        input_record_applyFrame(ready + 1);
        assert(libretro_host.inputMask[0] == ((1u << 2) | 1u));
        input_record_repackLoadState(0, ready + 2);
        input_record_applyFrame(resume - 1);
        assert(libretro_host.inputMask[0] & 1u);
        input_record_repackLoadState(1, resume);
        input_record_applyFrame(resume + 1);
        assert(libretro_host.inputMask[0] == (1u << 2));
        assert(libretro_host.keyboardState[97]);
        input_record_applyFrame(resume + 2);
        assert(libretro_host.inputMask[0] == ((1u << 2) | (1u << 8)));
        assert(input_record_getSessionFrame(resume + 2) == 4);
        input_record_shutdown();
    }
    input_record_setPlaybackPath("sync-smoke.inputs");
    assert(input_record_init());
    assert(!input_record_repackGameReady(3));
    input_record_repackLoadState(0, 4);
    input_record_applyFrame(7);
    assert(libretro_host.inputMask[0] == (1u << 8));
    input_record_shutdown();
    memset(libretro_host.inputMask, 0, sizeof(libretro_host.inputMask));
    memset(libretro_host.keyboardState, 0, sizeof(libretro_host.keyboardState));
    debugger.frameCounter = 0;
}

static void
repack_test_readyBoundaries(void)
{
    const char *data;
    size_t size;
    assert(input_record_init());
    debugger.frameCounter = 100;
    assert(input_record_repackGameReady(101));
    libretro_host.inputMask[0] = 1;
    input_record_captureSessionInputs();
    input_record_recordJoypad(110, 0, 0, 0);
    assert(input_record_repackGameReady(500));
    input_record_recordJoypad(501, 0, 8, 1);
    assert(input_record_repackGameReady(900));
    input_record_recordJoypad(901, 0, 8, 0);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_REPACK_INPUT_V3\nR 0 F 1 S\nR 0 F 1 J 0 0 1\nR 0 F 9 J 0 0 0\n"
                         "R 1 F 1 J 0 8 1\nR 2 F 1 J 0 8 0\n"));
    repack_test_write("boundaries.inputs", data);
    input_record_shutdown();
    for (unsigned run = 0; run < 2; ++run) {
        uint64_t menu = run ? 10000 : 20;
        uint64_t game = menu + (run ? 10000 : 20);
        input_record_setPlaybackPath("boundaries.inputs");
        assert(input_record_init());
        assert(input_record_repackGameReady(10));
        libretro_host.inputMask[0] = 1u << 8;
        libretro_host.keyboardState[97] = 1;
        libretro_host.mouseButtonMask[0] = 1;
        input_record_applyFrame(11);
        assert(libretro_host.inputMask[0] == 1);
        assert(!libretro_host.keyboardState[97]);
        assert(!libretro_host.mouseButtonMask[0]);
        input_record_applyFrame(19);
        assert(libretro_host.inputMask[0] == 0);
        assert(input_record_repackGameReady(menu));
        input_record_applyFrame(menu + 1);
        assert(libretro_host.inputMask[0] == (1u << 8));
        assert(input_record_repackGameReady(game));
        input_record_applyFrame(game + 1);
        assert(libretro_host.inputMask[0] == 0);
        input_record_shutdown();
    }
    repack_test_write("legacy-sync.inputs", "E9K_REPACK_INPUT_V2\nR 0 F 10 J 0 0 1\n");
    input_record_setPlaybackPath("legacy-sync.inputs");
    assert(input_record_init());
    assert(input_record_repackGameReady(100));
    assert(!input_record_repackGameReady(105));
    input_record_applyFrame(110);
    assert(libretro_host.inputMask[0] == 1);
    input_record_shutdown();
    memset(libretro_host.inputMask, 0, sizeof(libretro_host.inputMask));
    debugger.frameCounter = 0;
}

int
main(int argc, char **argv)
{
    assert(argc == 2);
    assert(chdir(argv[1]) == 0);
    repack_test_syncInputs();
    repack_test_readyBoundaries();
    const char *data = NULL;
    size_t size = 0;
    assert(input_record_init());
    assert(!input_record_isRecording());
    input_record_recordJoypad(1, 0, 3, 1);
    input_record_recordKey(2, 97, 97, 0, 1);
    input_record_recordCoreMouseMotion(3, 0, -5, 6);
    input_record_recordCoreMouseButton(3, 0, 2, 1);
    input_record_recordClear(4);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_INPUT_V1\nF 1 J 0 3 1\nF 2 K 97 97 0 1\nF 3 m 0 -5 6\nF 3 b 0 2 1\nF 4 C\n"));
    assert(size == strlen(data));
    for (unsigned i = 5; i < 3000; ++i) {
        input_record_recordJoypad(i, 0, 3, i % 2);
    }
    assert(input_record_getSessionData(&data, &size));
    assert(strstr(data, "F 2999 J 0 3 1\n"));
    input_record_restartSession(3000);
    input_record_recordJoypad(3001, 0, 3, 1);
    input_record_recordKey(3002, 97, 97, 0, 1);
    input_record_recordCoreMouseMotion(3003, 0, -5, 6);
    input_record_recordCoreMouseButton(3003, 0, 2, 1);
    input_record_recordClear(3004);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_INPUT_V1\nF 1 J 0 3 1\nF 2 K 97 97 0 1\nF 3 m 0 -5 6\nF 3 b 0 2 1\nF 4 C\n"));
    input_record_restartSession(6000);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_INPUT_V1\n"));
    input_record_shutdown();
    assert(!input_record_getSessionData(&data, &size));

    input_record_setRecordPath("explicit.inputs");
    assert(input_record_init());
    assert(input_record_isRecording());
    assert(input_record_getSessionFrame(5) == 5);
    input_record_recordJoypad(1, 0, 3, 1);
    assert(input_record_getSessionData(&data, &size));
    FILE *record = fopen("explicit.inputs", "r");
    assert(record);
    char disk[256] = {0};
    assert(fread(disk, 1, sizeof(disk), record) == size);
    assert(!strcmp(disk, data));
    fclose(record);
    input_record_shutdown();

    input_record_setPlaybackPath("explicit.inputs");
    assert(input_record_init());
    assert(input_record_isPlayback());
    assert(!input_record_getSessionData(&data, &size));
    input_record_applyFrame(1);
    assert(libretro_host.inputMask[0] == (1u << 3));
    input_record_shutdown();

    assert(input_record_init());
    input_record_recordJoypad(1, 0, 3, 1);
    assert(debugger_platform_makeDir("system"));
    assert(debugger_platform_makeDir("saves"));
    assert(debugger_platform_makeDir("uae"));
    assert(debugger_platform_makeDir("uae/Work folder"));
    assert(debugger_platform_makeDir("uae/Work folder/empty"));
    repack_test_write("system/kick.rom", "kickstart bytes");
    struct utimbuf oldTime = { 252460800, 252460800 };
    assert(utime("system/kick.rom", &oldTime) == 0);
    repack_test_write("saves/game.cfg", "per-game config");
    repack_test_write("uae/game.adf", "floppy bytes");
    repack_test_write("uae/drive,one.hdf", "hard disk bytes");
    repack_test_write("uae/Work folder/hello", "mounted folder bytes");
    char accentedDirectory[PATH_MAX];
    char accentedFile[PATH_MAX];
    repack_test_localPath(accentedDirectory, sizeof(accentedDirectory), "uae/Work folder/fran\xc3\xa7" "ais");
    repack_test_localPath(accentedFile, sizeof(accentedFile),
                         "uae/Work folder/fran\xc3\xa7" "ais/canada_fran\xc3\xa7" "ais.country");
    assert(debugger_platform_makeDir(accentedDirectory));
    repack_test_write(accentedFile, "country bytes");
    repack_test_write("core.bin", "core build bytes");
    repack_test_write("uae/game.uae",
        "cpu_type=68000\nkickstart_rom_file=system/kick.rom\nfloppy0=game.adf\n"
        "hardfile2=rw,DH0:\"drive,one.hdf\",32,1,2,512,0,,uae0\n"
        "filesystem2=rw,DH1:Work:\"Work folder/\",0\n");
#ifdef _WIN32
    char workingDirectory[PATH_MAX];
    assert(getcwd(workingDirectory, sizeof(workingDirectory)));
    FILE *uaeFile = fopen("uae/game.uae", "wb");
    assert(uaeFile);
    assert(fputs("cpu_type=68000\nkickstart_rom_file=system/kick.rom\nfloppy0=game.adf\n"
                 "hardfile2=rw,DH0:\"drive,one.hdf\",32,1,2,512,0,,uae0\n"
                 "filesystem2=rw,DH1:Work:\"", uaeFile) >= 0);
    for (const char *p = workingDirectory; *p; ++p) {
        if (*p == '\\' || *p == '/') {
            assert(fputs("\\\\", uaeFile) >= 0);
        } else {
            assert(fputc(*p, uaeFile) != EOF);
        }
    }
    assert(fputs("\\\\uae\\\\Work folder\\\\\",0\n", uaeFile) >= 0);
    assert(fclose(uaeFile) == 0);
#endif
    target_ctor();
    target = target_getByIndex(TARGET_AMIGA);
    e9ui = &_e9ui;
    libretro_host.running = true;
    strcpy(libretro_host.romPath, "uae/game.uae");
    strcpy(libretro_host.corePath, "core.bin");
    strcpy(debugger.libretro.systemDir, "system");
    strcpy(debugger.libretro.saveDir, "saves");
    strcpy(debugger.config.amiga.libretro.romPath, "/original-machine/game.uae");
    strcpy(debugger.config.amiga.libretro.sourceDir, "/original-machine/source");
    debugger.config.amiga.libretro.audioBufferMs = 123;
    debugger.frameCounter = 4000;
    libretro_host.reset = repack_test_resetCore;
    memset(libretro_host.inputMask, 0, sizeof(libretro_host.inputMask));
    memset(libretro_host.keyboardState, 0, sizeof(libretro_host.keyboardState));
    libretro_host.inputMask[0] = 1u << 3;
    assert(libretro_host_resetCore());
    assert(repack_test_resetCount == 1);
    assert(input_record_getSessionData(&data, &size));
    assert(!strcmp(data, "E9K_INPUT_V1\nF 1 J 0 3 1\n"));
    assert(input_record_getSessionFrame(debugger.frameCounter) == 0);
    debugger.frameCounter = 4005;
    assert(input_record_getSessionFrame(debugger.frameCounter) == 5);
    assert(repack_export("session"));
    assert(access("session", F_OK) != 0);
    assert(access("session.zip", F_OK) == 0);
    assert(repack_export("uppercase.ZIP"));
    assert(access("uppercase.ZIP", F_OK) == 0);
    assert(access("uppercase.ZIP.zip", F_OK) != 0);
    assert(repack_export("session.zip"));
    mz_zip_archive zip = {0};
    assert(mz_zip_reader_init_file(&zip, "session.zip", 0));
    assert(mz_zip_validate_archive(&zip, 0));
    char *notes = repack_test_extract(&zip, "README.txt");
    assert(strstr(notes, "Export frame: 5\n"));
    free(notes);
    char *inputs = repack_test_extract(&zip, "inputs.e9k");
    assert(!strcmp(inputs, "E9K_INPUT_V1\nF 1 J 0 3 1\n"));
    free(inputs);
    char *uae = repack_test_extract(&zip, "session.uae");
    assert(strstr(uae, "floppy0=media/1/game.adf\n"));
    assert(strstr(uae, "DH0:\"media/2/drive,one.hdf\",32,1,2,512"));
    assert(strstr(uae, "DH1:Work:\"media/3/drive\",0"));
    free(uae);
    char *media = repack_test_extract(&zip, "media/3/drive/hello");
    assert(!strcmp(media, "mounted folder bytes"));
    free(media);
    media = repack_test_extract(&zip, "media/3/drive/fran\xc3\xa7" "ais/canada_fran\xc3\xa7" "ais.country");
    assert(!strcmp(media, "country bytes"));
    free(media);
    assert(mz_zip_reader_locate_file(&zip, "media/3/drive/fran\xc3\xa7" "ais/", NULL, 0) >= 0);
    assert(mz_zip_reader_locate_file(&zip, "media/3/drive/empty/", NULL, 0) >= 0);
    assert(mz_zip_reader_locate_file(&zip, "system/kick.rom", NULL, 0) >= 0);
    assert(mz_zip_reader_locate_file(&zip, "saves/game.cfg", NULL, 0) < 0);
    assert(mz_zip_reader_locate_file(&zip, "saves/", NULL, 0) < 0);
    assert(mz_zip_reader_locate_file(&zip, "debugger-original.cfg", NULL, 0) >= 0);
    assert(mz_zip_reader_locate_file(&zip, "core/core.bin", NULL, 0) >= 0);
    mz_zip_reader_end(&zip);

    repack_requestReplay("session.zip");
    assert(repack_prepareReplay());
    assert(repack_isReplay());
    assert(strstr(repack_replayCorePath(), "/core/core.bin"));
    char extractedRoot[PATH_MAX];
    strcpy(extractedRoot, repack_replayCorePath());
    *strstr(extractedRoot, "/core/core.bin") = '\0';
    char extractedName[PATH_MAX];
    repack_test_localPath(extractedName, sizeof(extractedName),
                         "media/3/drive/fran\xc3\xa7" "ais/canada_fran\xc3\xa7" "ais.country");
    char extractedPath[PATH_MAX];
    assert(debugger_platform_pathJoin(extractedPath, sizeof(extractedPath), extractedRoot, extractedName));
    FILE *country = fopen(extractedPath, "rb");
    assert(country);
    char countryBytes[32] = {0};
    assert(fread(countryBytes, 1, sizeof(countryBytes) - 1, country) == strlen("country bytes"));
    assert(!strcmp(countryBytes, "country bytes"));
    assert(fclose(country) == 0);
    assert(!strcmp(target->defaultCorePath(), repack_replayCorePath()));
    assert(!strcmp(debugger_configPath(), repack_replayConfigPath()));
    assert(strstr(debugger.cliConfig.amiga.libretro.romPath, "/_replay/game.uae"));
    assert(strstr(debugger.cliConfig.amiga.libretro.saveDir, "/_replay/saves"));
    struct stat saveInfo;
    assert(stat(debugger.cliConfig.amiga.libretro.saveDir, &saveInfo) == 0 && S_ISDIR(saveInfo.st_mode));
    char savedFile[PATH_MAX];
    assert(debugger_platform_pathJoin(savedFile, sizeof(savedFile), debugger.cliConfig.amiga.libretro.saveDir, "game.cfg"));
    assert(stat(savedFile, &saveInfo) != 0);
    FILE *relocated = fopen(debugger.cliConfig.amiga.libretro.romPath, "rb");
    assert(relocated);
    char relocatedText[16384] = {0};
    assert(fread(relocatedText, 1, sizeof(relocatedText) - 1, relocated) > 0);
    fclose(relocated);
    assert(strstr(relocatedText, "/media/1/game.adf"));
    assert(!strstr(relocatedText, "=media/"));
    config_loadConfig();
    assert(debugger.config.amiga.libretro.audioBufferMs == 123);
    assert(debugger.config.amiga.libretro.sourceDir[0] == '\0');
    assert(!strcmp(debugger.config.amiga.libretro.romPath, debugger.cliConfig.amiga.libretro.romPath));
    input_record_shutdown();
    input_record_setPlaybackPath(debugger.playbackPath);
    assert(input_record_init());
    assert(input_record_isPlayback());
    input_record_applyFrame(1);
    assert(libretro_host.inputMask[0] == (1u << 3));
    debugger.frameCounter = 4;
    assert(!repack_replayFinished());
    debugger.frameCounter = 5;
    assert(repack_replayFinished());
    input_record_stopPlayback();
    assert(!input_record_isPlayback());
    assert(libretro_host.inputMask[0] == (1u << 3));
    libretro_host_setJoypadState(0, 3, 0);
    assert(libretro_host.inputMask[0] == 0);
    input_record_applyFrame(1);
    assert(libretro_host.inputMask[0] == 0);
    char extractedCore[PATH_MAX];
    strcpy(extractedCore, repack_replayCorePath());
    repack_cleanupReplay();
    assert(!repack_isReplay());
    assert(access(extractedCore, F_OK) != 0);
    assert(access("uae/game.adf", F_OK) == 0);
    input_record_shutdown();
    assert(input_record_init());

    assert(input_record_repackGameReady(500));
    input_record_recordJoypad(501, 0, 0, 1);
    input_record_repackLoadState(0, 502);
    input_record_recordJoypad(503, 0, 0, 0);
    input_record_repackLoadState(1, 1000);
    debugger.frameCounter = 1005;
    assert(repack_export("synchronized.zip"));
    input_record_shutdown();
    repack_requestReplay("synchronized.zip");
    assert(repack_prepareReplay());
    input_record_setPlaybackPath(debugger.playbackPath);
    assert(input_record_init());
    assert(!repack_replayFinished());
    assert(input_record_repackGameReady(50));
    input_record_applyFrame(51);
    assert(libretro_host.inputMask[0] == 1u);
    input_record_repackLoadState(0, 52);
    debugger.frameCounter = 9999;
    assert(!repack_replayFinished());
    input_record_repackLoadState(1, 10000);
    input_record_applyFrame(10001);
    assert(libretro_host.inputMask[0] == 0);
    debugger.frameCounter = 10004;
    assert(!repack_replayFinished());
    debugger.frameCounter = 10005;
    assert(repack_replayFinished());
    input_record_shutdown();
    repack_cleanupReplay();
    assert(input_record_init());

    memset(&zip, 0, sizeof(zip));
    assert(mz_zip_writer_init_file(&zip, "unsafe.zip", 0));
    assert(mz_zip_writer_add_mem(&zip, "../escape", "bad", 3, 0));
    assert(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    repack_requestReplay("unsafe.zip");
    assert(!repack_prepareReplay());
    assert(!repack_isReplay());

    repack_test_write("uae/game.uae", "floppy0=missing.adf\n");
    assert(!repack_export("session.zip"));
    memset(&zip, 0, sizeof(zip));
    assert(mz_zip_reader_init_file(&zip, "session.zip", 0));
    assert(mz_zip_validate_archive(&zip, 0));
    mz_zip_reader_end(&zip);

    repack_test_write("uae/game.uae", "filesystem2=rw,DH0:Work:\"Work folder\",0\n");
#ifndef _WIN32
    assert(symlink(".", "uae/Work folder/cycle") == 0);
    assert(!repack_export("cycle.zip"));
    assert(access("cycle.zip", F_OK) != 0);
#endif
    input_record_shutdown();
    puts("repack_test: passed");
    return 0;
}
