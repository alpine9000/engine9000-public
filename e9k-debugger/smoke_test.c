/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include <SDL.h>
#include <SDL_image.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "smoke_test.h"
#include "smoke_present.h"
#include "smoke_pixels.h"
#include "smoke_prefetch.h"
#include "target.h"
#include "debugger.h"
#include "debug.h"
#include "libretro_host.h"
#include "ui_test.h"
#include "strutil.h"

static smoke_prefetch_t *smoke_test_prefetch;
static char smoke_test_folder[PATH_MAX];
static int smoke_test_enabled = 0;
static int smoke_test_startOnWrite = 0;
static int smoke_test_started = 0;
static uint64_t smoke_test_frameBase = 0;
static int smoke_test_captureEnabled = 0;
static uint64_t smoke_test_pausedFrame = 0;
static int smoke_test_onPresentMode = 0;
static int smoke_test_presentFailed = 0;
static int smoke_test_skipMetadataAnnounced = 0;
static smoke_present_t smoke_test_presentState;
static void (*smoke_test_capturePendingCallback)(int pending);
static uint64_t smoke_test_presentFrames = 0;
static uint64_t smoke_test_presentExpected = 0;
static FILE *smoke_test_presentIndex = NULL;
static smoke_test_mode_t smoke_test_mode = SMOKE_TEST_MODE_NONE;
static int smoke_test_openOnFail = 0;
static int smoke_test_threshold = 1;
static smoke_test_ranges_t smoke_test_ignoreRows;
static smoke_test_ranges_t smoke_test_ignoreColumns;
static int smoke_test_noAudio = 0;
static int smoke_test_compareFailures = 0;
static FILE *smoke_test_audioOut = NULL;
static FILE *smoke_test_audioIn = NULL;
static uint64_t smoke_test_audioBytesWritten = 0;
static uint64_t smoke_test_audioBytesRead = 0;
static uint64_t smoke_test_audioExpectedBytes = 0;
static int smoke_test_audioSampleRate = 44100;
static int smoke_test_audioChannels = 2;
static int smoke_test_audioFailed = 0;
static int smoke_test_audioFormatSet = 0;
static int smoke_test_audioCompareOpened = 0;

enum {
    SMOKE_TEST_WAV_HEADER_SIZE = 44
};

static void
smoke_test_writeLe16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xffu);
    dst[1] = (uint8_t)((value >> 8) & 0xffu);
}

static void
smoke_test_writeLe32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)(value & 0xffu);
    dst[1] = (uint8_t)((value >> 8) & 0xffu);
    dst[2] = (uint8_t)((value >> 16) & 0xffu);
    dst[3] = (uint8_t)((value >> 24) & 0xffu);
}

static uint16_t
smoke_test_readLe16(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
}

static uint32_t
smoke_test_readLe32(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void
smoke_test_makeWavHeader(uint8_t *header, uint32_t dataBytes)
{
    uint16_t channels = (uint16_t)(smoke_test_audioChannels > 0 ? smoke_test_audioChannels : 2);
    uint32_t sampleRate = (uint32_t)(smoke_test_audioSampleRate > 0 ? smoke_test_audioSampleRate : 44100);
    uint16_t bitsPerSample = 16;
    uint16_t blockAlign = (uint16_t)(channels * (bitsPerSample / 8u));
    uint32_t byteRate = sampleRate * (uint32_t)blockAlign;

    memcpy(header + 0, "RIFF", 4);
    smoke_test_writeLe32(header + 4, 36u + dataBytes);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    smoke_test_writeLe32(header + 16, 16u);
    smoke_test_writeLe16(header + 20, 1u);
    smoke_test_writeLe16(header + 22, channels);
    smoke_test_writeLe32(header + 24, sampleRate);
    smoke_test_writeLe32(header + 28, byteRate);
    smoke_test_writeLe16(header + 32, blockAlign);
    smoke_test_writeLe16(header + 34, bitsPerSample);
    memcpy(header + 36, "data", 4);
    smoke_test_writeLe32(header + 40, dataBytes);
}

static void
smoke_test_closeAudioOut(void)
{
    if (!smoke_test_audioOut) {
        return;
    }
    uint8_t header[SMOKE_TEST_WAV_HEADER_SIZE];
    uint32_t dataBytes = UINT32_MAX;
    if (smoke_test_audioBytesWritten < UINT32_MAX) {
        dataBytes = (uint32_t)smoke_test_audioBytesWritten;
    }
    smoke_test_makeWavHeader(header, dataBytes);
    if (fseek(smoke_test_audioOut, 0, SEEK_SET) == 0) {
        fwrite(header, 1, sizeof(header), smoke_test_audioOut);
    }
    fclose(smoke_test_audioOut);
    smoke_test_audioOut = NULL;
}

static void
smoke_test_closeAudioIn(void)
{
    if (smoke_test_audioIn) {
        fclose(smoke_test_audioIn);
        smoke_test_audioIn = NULL;
    }
}

void
smoke_test_setFolder(const char *path)
{
    if (!path || !*path) {
        smoke_test_folder[0] = '\0';
        smoke_test_enabled = 0;
        return;
    }
    strutil_strlcpy(smoke_test_folder, sizeof(smoke_test_folder), path);
}

void
smoke_test_setMode(smoke_test_mode_t mode)
{
    smoke_test_mode = mode;
}

smoke_test_mode_t
smoke_test_getMode(void)
{
    return smoke_test_mode;
}

void
smoke_test_setOpenOnFail(int enable)
{
    smoke_test_openOnFail = enable ? 1 : 0;
}

void
smoke_test_setThreshold(int threshold)
{
    smoke_test_threshold = threshold > 0 ? threshold : 1;
}

void
smoke_test_setStartOnWrite(int enabled)
{
    smoke_test_startOnWrite = enabled ? 1 : 0;
}

static int
smoke_test_makeDir(const char *path)
{
    return debugger_platform_makeDir(path);
}

static int
smoke_test_hasSuffix(const char *name, const char *suffix)
{
    if (!name || !suffix) {
        return 0;
    }
    size_t nameLen = strlen(name);
    size_t suffixLen = strlen(suffix);
    if (suffixLen == 0 || nameLen < suffixLen) {
        return 0;
    }
    const char *tail = name + (nameLen - suffixLen);
    if (!debugger_platform_caseInsensitivePaths()) {
        return strcmp(tail, suffix) == 0 ? 1 : 0;
    }
    for (size_t i = 0; i < suffixLen; ++i) {
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)suffix[i])) {
            return 0;
        }
    }
    return 1;
}

static int
smoke_test_clearFolderEntry(const char *path, void *user)
{
    int clearInputs = user ? (*(const int *)user) : 0;
    if (!path || !*path) {
        return 1;
    }
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *base = slash > back ? slash : back;
    const char *name = base ? base + 1 : path;
    if (smoke_test_hasSuffix(name, ".png") ||
        smoke_test_hasSuffix(name, ".wav") ||
        strcmp(name, "present.frames") == 0 ||
        (clearInputs && smoke_test_hasSuffix(name, ".inp"))) {
        remove(path);
    }
    return 1;
}

static void
smoke_test_clearFolder(const char *path, int clearInputs)
{
    if (!path || !*path) {
        return;
    }
    debugger_platform_scanFolder(path, smoke_test_clearFolderEntry, &clearInputs);
}

static int
smoke_test_audioPath(char *out, size_t cap)
{
    if (!out || cap == 0 || !smoke_test_folder[0]) {
        return 0;
    }
    return debugger_platform_pathJoin(out, cap, smoke_test_folder, "audio.wav");
}

static int
smoke_test_openAudioOut(void)
{
    char path[PATH_MAX];
    if (!smoke_test_audioPath(path, sizeof(path))) {
        return 0;
    }
    smoke_test_audioOut = fopen(path, "wb");
    if (!smoke_test_audioOut) {
        debug_error("smoke-test: failed to open audio output %s", path);
        return 0;
    }
    uint8_t header[SMOKE_TEST_WAV_HEADER_SIZE];
    smoke_test_makeWavHeader(header, 0);
    if (fwrite(header, 1, sizeof(header), smoke_test_audioOut) != sizeof(header)) {
        debug_error("smoke-test: failed to write audio header %s", path);
        smoke_test_closeAudioOut();
        return 0;
    }
    smoke_test_audioBytesWritten = 0;
    return 1;
}

static int
smoke_test_openAudioIn(void)
{
    if (smoke_test_noAudio) {
        return 1;
    }
    char path[PATH_MAX];
    if (!smoke_test_audioPath(path, sizeof(path))) {
        return 0;
    }
    smoke_test_audioIn = fopen(path, "rb");
    if (!smoke_test_audioIn) {
        debug_printf("smoke-test: expected audio not found, skipping audio compare (%s)", path);
        return 1;
    }
    uint8_t header[SMOKE_TEST_WAV_HEADER_SIZE];
    if (fread(header, 1, sizeof(header), smoke_test_audioIn) != sizeof(header)) {
        debug_error("smoke-test: failed to read expected audio header %s", path);
        smoke_test_audioFailed = 1;
        smoke_test_closeAudioIn();
        return 0;
    }
    if (memcmp(header + 0, "RIFF", 4) != 0 ||
        memcmp(header + 8, "WAVE", 4) != 0 ||
        memcmp(header + 12, "fmt ", 4) != 0 ||
        memcmp(header + 36, "data", 4) != 0 ||
        smoke_test_readLe32(header + 16) != 16u ||
        smoke_test_readLe16(header + 20) != 1u ||
        smoke_test_readLe16(header + 22) != 2u ||
        smoke_test_readLe16(header + 34) != 16u) {
        debug_error("smoke-test: unsupported expected audio format %s", path);
        smoke_test_audioFailed = 1;
        smoke_test_closeAudioIn();
        return 0;
    }
    uint32_t sampleRate = smoke_test_readLe32(header + 24);
    if (smoke_test_audioFormatSet && sampleRate != (uint32_t)smoke_test_audioSampleRate) {
        debug_error("smoke-test: expected audio sample rate %u, got %d",
                    sampleRate, smoke_test_audioSampleRate);
        smoke_test_audioFailed = 1;
        smoke_test_closeAudioIn();
        return 0;
    }
    smoke_test_audioExpectedBytes = smoke_test_readLe32(header + 40);
    smoke_test_audioBytesRead = 0;
    smoke_test_audioCompareOpened = 1;
    return 1;
}

static void
smoke_test_resetAudioState(void)
{
    smoke_test_closeAudioOut();
    smoke_test_closeAudioIn();
    smoke_test_audioBytesWritten = 0;
    smoke_test_audioBytesRead = 0;
    smoke_test_audioExpectedBytes = 0;
    smoke_test_audioSampleRate = 44100;
    smoke_test_audioChannels = 2;
    smoke_test_audioFailed = 0;
    smoke_test_audioFormatSet = 0;
    smoke_test_audioCompareOpened = 0;
}

static int
smoke_test_initPresent(void)
{
    char path[PATH_MAX];
    if (!debugger_platform_pathJoin(path, sizeof(path), smoke_test_folder, "present.frames")) {
        return 0;
    }
    smoke_present_reset(&smoke_test_presentState);
    smoke_test_presentFailed = 0;
    smoke_test_skipMetadataAnnounced = 0;
    smoke_test_presentFrames = 0;
    smoke_test_presentExpected = 0;
    if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE) {
        FILE *file = fopen(path, "r");
        if (!smoke_test_onPresentMode) {
            if (file) {
                fclose(file);
                debug_error("smoke-test: presentation baseline requires --smoke-on-present");
                return 0;
            }
            return 1;
        }
        unsigned long long expected = 0;
        if (!file) {
            debug_error("smoke-on-present: record a presentation baseline first");
            return 0;
        }
        int valid = fscanf(file, "E9K-PRESENT-2 %llu", &expected) == 1 && expected > 0;
        fclose(file);
        if (!valid) {
            debug_error("smoke-on-present: baseline must use E9K-PRESENT-2 full-scanout capture; record it again");
            return 0;
        }
        smoke_test_presentExpected = (uint64_t)expected;
    } else if (smoke_test_onPresentMode) {
        smoke_test_presentIndex = fopen(path, "w+");
        if (!smoke_test_presentIndex) {
            debug_error("smoke-on-present: cannot create presentation index");
            return 0;
        }
        fprintf(smoke_test_presentIndex, "E9K-PRESENT-2 %020llu\n", 0ull);
        fflush(smoke_test_presentIndex);
    }
    return 1;
}

void
smoke_test_presentUnavailable(void)
{
    debug_error("smoke-on-present: core lacks presentation metadata support; rebuild ami9000");
    smoke_test_presentFailed = 1;
}

void
smoke_test_setCapturePendingCallback(void (*callback)(int pending))
{
    smoke_test_capturePendingCallback = callback;
}

void
smoke_test_onPresent(uint64_t frame, int skipNextVideo, unsigned flags)
{
    if (!smoke_test_onPresentMode || !smoke_test_enabled || !smoke_test_captureEnabled) {
        return;
    }
    if (!smoke_present_mark(&smoke_test_presentState, frame, skipNextVideo, flags)) {
        debug_error("smoke-on-present: multiple presentations before a full scanout");
        smoke_test_presentFailed = 1;
    } else if (smoke_test_capturePendingCallback && smoke_test_presentState.count == 1) {
        smoke_test_capturePendingCallback(1);
    }
}

int
smoke_test_init(void)
{
    smoke_prefetch_stop(smoke_test_prefetch);
    smoke_test_prefetch = NULL;
    smoke_test_resetAudioState();
    smoke_test_started = smoke_test_startOnWrite ? 0 : 1;
    smoke_test_frameBase = 0;
    smoke_test_captureEnabled = smoke_test_started;
    smoke_test_pausedFrame = 0;
    smoke_test_compareFailures = 0;
    if (!smoke_test_folder[0]) {
        smoke_test_enabled = 0;
        return 1;
    }
    if (!smoke_test_makeDir(smoke_test_folder)) {
        debug_error("smoke-test: failed to create folder %s", smoke_test_folder);
        smoke_test_enabled = 0;
        return 0;
    }
    if (smoke_test_mode == SMOKE_TEST_MODE_RECORD) {
        smoke_test_clearFolder(smoke_test_folder, 1);
    } else if (smoke_test_mode == SMOKE_TEST_MODE_REMAKE) {
        smoke_test_clearFolder(smoke_test_folder, 0);
    }
    if (smoke_test_mode == SMOKE_TEST_MODE_NONE) {
        smoke_test_enabled = 0;
        return 1;
    }
    if (!smoke_test_initPresent()) {
        smoke_test_enabled = 0;
        return 0;
    }
    if (!smoke_test_started) {
        smoke_test_enabled = 1;
        return 1;
    }
    if (smoke_test_mode == SMOKE_TEST_MODE_RECORD ||
        smoke_test_mode == SMOKE_TEST_MODE_REMAKE) {
        if (!smoke_test_openAudioOut()) {
            smoke_test_enabled = 0;
            return 0;
        }
    } else if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE) {
        if (!smoke_test_openAudioIn()) {
            smoke_test_enabled = 0;
            return 0;
        }
    }
    smoke_test_enabled = 1;
    return 1;
}

void
smoke_test_shutdown(void)
{
    smoke_prefetch_stop(smoke_test_prefetch);
    smoke_test_prefetch = NULL;
    if (smoke_test_presentIndex) {
        fclose(smoke_test_presentIndex);
        smoke_test_presentIndex = NULL;
    }
    smoke_test_capturePendingCallback = NULL;
    smoke_test_onPresentMode = 0;
    smoke_test_presentFailed = 0;
    smoke_test_skipMetadataAnnounced = 0;
    smoke_test_presentFrames = 0;
    smoke_test_presentExpected = 0;
    smoke_present_reset(&smoke_test_presentState);
    smoke_test_closeAudioOut();
    smoke_test_closeAudioIn();
    smoke_test_enabled = 0;
    smoke_test_startOnWrite = 0;
    smoke_test_started = 0;
    smoke_test_frameBase = 0;
    smoke_test_captureEnabled = smoke_test_started;
    smoke_test_pausedFrame = 0;
    smoke_test_mode = SMOKE_TEST_MODE_NONE;
    smoke_test_openOnFail = 0;
    smoke_test_threshold = 1;
    smoke_test_ignoreRows.count = 0;
    smoke_test_ignoreColumns.count = 0;
    smoke_test_noAudio = 0;
    smoke_test_compareFailures = 0;
}

int
smoke_test_isEnabled(void)
{
    return smoke_test_enabled ? 1 : 0;
}

int
smoke_test_isWaitingForStart(void)
{
    return smoke_test_enabled && smoke_test_startOnWrite && !smoke_test_started;
}

int
smoke_test_hasStarted(void)
{
    return smoke_test_started ? 1 : 0;
}

int
smoke_test_startFromFrame(uint64_t frame)
{
    if (!smoke_test_isWaitingForStart()) {
        return 0;
    }
    int sampleRate = smoke_test_audioSampleRate;
    int channels = smoke_test_audioChannels;
    int formatSet = smoke_test_audioFormatSet;
    smoke_test_resetAudioState();
    smoke_test_audioSampleRate = sampleRate;
    smoke_test_audioChannels = channels;
    smoke_test_audioFormatSet = formatSet;
    if (smoke_test_mode == SMOKE_TEST_MODE_RECORD ||
        smoke_test_mode == SMOKE_TEST_MODE_REMAKE) {
        if (!smoke_test_openAudioOut()) {
            return 0;
        }
    } else if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE) {
        if (!smoke_test_openAudioIn()) {
            return 0;
        }
    }
    smoke_test_started = 1;
    smoke_test_captureEnabled = 1;
    smoke_test_frameBase = frame;
    debug_printf("smoke-test: started on debug write at frame #%llu", (unsigned long long)frame);
    return 1;
}

void
smoke_test_setCaptureEnabled(int enabled, uint64_t frame)
{
    if (!smoke_test_enabled) {
        return;
    }
    if (!smoke_test_started) {
        if (enabled) {
            smoke_test_startFromFrame(frame);
        }
        return;
    }
    enabled = enabled != 0;
    if (enabled == smoke_test_captureEnabled) {
        return;
    }
    if (enabled) {
        smoke_test_frameBase += frame - smoke_test_pausedFrame;
    } else {
        smoke_test_pausedFrame = frame;
        for (unsigned i = 0; i < smoke_test_presentState.count; ++i) {
            if ((smoke_test_presentState.flags[i] & (SMOKE_PRESENT_TRACKED | SMOKE_PRESENT_LATE)) ==
                (SMOKE_PRESENT_TRACKED | SMOKE_PRESENT_LATE)) {
                printf("smoke-test: skipped presentation near #%llu (pause)\n",
                       (unsigned long long)smoke_test_presentFrames);
            }
        }
        if (smoke_test_capturePendingCallback && smoke_test_presentState.count) {
            smoke_test_capturePendingCallback(0);
        }
        smoke_present_reset(&smoke_test_presentState);
    }
    smoke_test_captureEnabled = enabled;
    printf("smoke-test: %s at frame #%llu\n", enabled ? "resumed" : "paused",
           (unsigned long long)frame);
}

int
smoke_test_getRecordPath(char *out, size_t cap)
{
    if (!out || cap == 0 || !smoke_test_folder[0]) {
        return 0;
    }
    return debugger_platform_pathJoin(out, cap, smoke_test_folder, "smoketest.inp");
}

void
smoke_test_reset(struct e9k_debugger *dbg)
{
    if (!dbg) {
        return;
    }
    dbg->smokeTestPath[0] = '\0';
    dbg->smokeTestMode = SMOKE_TEST_MODE_NONE;
    dbg->smokeTestCompleted = 0;
    dbg->smokeTestFailed = 0;
    dbg->smokeTestExitCode = -1;
    dbg->smokeTestOpenOnFail = 0;
    dbg->smokeTestStartOnWrite = 0;
    dbg->smokeTestOnPresent = 0;
    dbg->smokeTestThreshold = 1;
    dbg->smokeTestIgnoreRows.count = 0;
    dbg->smokeTestIgnoreColumns.count = 0;
    dbg->smokeTestNoAudio = 0;
}

int
smoke_test_bootstrap(struct e9k_debugger *dbg)
{
    if (!dbg) {
        return 0;
    }
    if (dbg->cliPerf && (dbg->smokeTestMode != SMOKE_TEST_MODE_NONE ||
                         ui_test_getMode() != UI_TEST_MODE_NONE ||
                         dbg->recordPath[0] || dbg->playbackPath[0] ||
                         dbg->smokeDiskFramesPath[0])) {
        debug_error("perf: cannot combine with image tests, recording, playback or disk screenshots");
        return 0;
    }
    if (dbg->smokeTestMode == SMOKE_TEST_MODE_NONE) {
        if (dbg->smokeTestStartOnWrite || dbg->smokeTestOnPresent) {
            debug_error("smoke-start-on-write: requires --make-smoke, --remake-smoke, or --smoke-test");
            return 0;
        }
        return 1;
    }
    if (dbg->smokeTestNoInput && !dbg->smokeTestOnPresent) {
        debug_error("smoke-no-input: requires --smoke-on-present so target exit validates all reference frames");
        return 0;
    }
    if (dbg->smokeTestNoInput && (dbg->recordPath[0] || dbg->playbackPath[0])) {
        debug_error("smoke-no-input: cannot combine with --record or --playback");
        return 0;
    }
    if (dbg->smokeTestOnPresent && target != target_getByIndex(TARGET_AMIGA)) {
        debug_error("smoke-on-present: currently requires the Amiga target");
        return 0;
    }
    if (dbg->smokeTestOnPresent && !dbg->smokeTestNoAudio) {
        debug_error("smoke-on-present: requires --smoke-no-audio; audio uses emulator time");
        return 0;
    }
    if (ui_test_getMode() != UI_TEST_MODE_NONE) {
        debug_error("test: cannot combine --make-test/--remake-test/--test with smoke test options");
        return 0;
    }
    if (dbg->smokeTestMode == SMOKE_TEST_MODE_COMPARE ||
        dbg->smokeTestMode == SMOKE_TEST_MODE_REMAKE) {
        dbg->speedMultiplier = 10;
    }
    if (dbg->smokeTestMode == SMOKE_TEST_MODE_RECORD) {
        if (dbg->playbackPath[0]) {
            debug_error("make-smoke: cannot use --playback with --make-smoke");
            return 0;
        }
    } else if (dbg->smokeTestMode == SMOKE_TEST_MODE_COMPARE ||
               dbg->smokeTestMode == SMOKE_TEST_MODE_REMAKE) {
        if (dbg->recordPath[0] || dbg->playbackPath[0]) {
            debug_error("%s: cannot combine with --record or --playback",
                        dbg->smokeTestMode == SMOKE_TEST_MODE_REMAKE ? "remake-smoke" : "smoke-test");
            return 0;
        }
    }
    smoke_test_setFolder(dbg->smokeTestPath);
    smoke_test_setMode((smoke_test_mode_t)dbg->smokeTestMode);
    smoke_test_setOpenOnFail(dbg->smokeTestOpenOnFail);
    smoke_test_setThreshold(dbg->smokeTestThreshold);
    smoke_test_ignoreRows = dbg->smokeTestIgnoreRows;
    smoke_test_ignoreColumns = dbg->smokeTestIgnoreColumns;
    smoke_test_noAudio = dbg->smokeTestNoAudio;
    smoke_test_setStartOnWrite(dbg->smokeTestStartOnWrite);
    smoke_test_onPresentMode = dbg->smokeTestOnPresent;
    if (!smoke_test_init()) {
        return 0;
    }
    char path[PATH_MAX];
    if (!dbg->smokeTestNoInput && smoke_test_getRecordPath(path, sizeof(path))) {
        if (dbg->smokeTestMode == SMOKE_TEST_MODE_RECORD) {
            strutil_strlcpy(dbg->recordPath, sizeof(dbg->recordPath), path);
        } else if (dbg->smokeTestMode == SMOKE_TEST_MODE_COMPARE ||
                   dbg->smokeTestMode == SMOKE_TEST_MODE_REMAKE) {
            strutil_strlcpy(dbg->playbackPath, sizeof(dbg->playbackPath), path);
        }
    }
    return 1;
}

int
smoke_test_getExitCode(const struct e9k_debugger *dbg)
{
    if (!dbg) {
        return -1;
    }
    if (smoke_test_onPresentMode &&
        (smoke_test_presentFailed || !smoke_test_presentFrames || smoke_test_presentState.count ||
         (smoke_test_mode == SMOKE_TEST_MODE_COMPARE && smoke_test_finishScreenCompare()))) {
        debug_error("*** SMOKE TEST FAILED ***");
        return 1;
    }
    return dbg->smokeTestExitCode;
}

void
smoke_test_cleanup(void)
{
    smoke_test_shutdown();
}

static int
smoke_test_writeDiffImage(uint64_t frame, const uint8_t *data, int width, int height, size_t pitch,
                          char *outPath, size_t cap)
{
    char name[64];
    snprintf(name, sizeof(name), "diff-%llu.png", (unsigned long long)frame);
    char path[PATH_MAX];
    if (!debugger_platform_pathJoin(path, sizeof(path), smoke_test_folder, name)) {
        return 0;
    }
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormatFrom(
        (void *)data, width, height, 32, (int)pitch, SDL_PIXELFORMAT_XRGB8888);
    if (!surface) {
        return 0;
    }
    if (IMG_SavePNG(surface, path) == 0 && outPath && cap > 0) {
        strncpy(outPath, path, cap - 1);
        outPath[cap - 1] = '\0';
    }
    SDL_FreeSurface(surface);
    return 1;
}

static int
smoke_test_writeDiffScript(uint64_t frame, const char *refPath, char *outMontage, size_t cap)
{
    if (!refPath || !*refPath) {
        return 0;
    }
    char testName[64];
    snprintf(testName, sizeof(testName), "diff-%llu.png", (unsigned long long)frame);
    char testPath[PATH_MAX];
    if (!debugger_platform_pathJoin(testPath, sizeof(testPath), smoke_test_folder, testName)) {
        return 0;
    }
    char compareName[64];
    snprintf(compareName, sizeof(compareName), "diff-%llu-compare.png", (unsigned long long)frame);
    char comparePath[PATH_MAX];
    if (!debugger_platform_pathJoin(comparePath, sizeof(comparePath), smoke_test_folder, compareName)) {
        return 0;
    }
    char montageName[64];
    snprintf(montageName, sizeof(montageName), "diff-%llu-triple.png", (unsigned long long)frame);
    char montagePath[PATH_MAX];
    if (!debugger_platform_pathJoin(montagePath, sizeof(montagePath), smoke_test_folder, montageName)) {
        return 0;
    }
    char scriptName[64];
    snprintf(scriptName, sizeof(scriptName), "diff-%llu.cmd", (unsigned long long)frame);
    char scriptPath[PATH_MAX];
    if (!debugger_platform_pathJoin(scriptPath, sizeof(scriptPath), smoke_test_folder, scriptName)) {
        return 0;
    }
    FILE *fp = fopen(scriptPath, "w");
    if (!fp) {
        return 0;
    }
    fprintf(fp, "magick compare -metric AE \"%s\" \"%s\" \"%s\"\n",
            refPath, testPath, comparePath);
    fprintf(fp, "magick montage \"%s\" \"%s\" \"%s\" -tile 3x1 -geometry +0+0 \"%s\"\n",
            refPath, testPath, comparePath, montagePath);
    fclose(fp);
    char cmdCompare[PATH_MAX * 3];
    char cmdMontage[PATH_MAX * 4];
    snprintf(cmdCompare, sizeof(cmdCompare),
             "magick compare -metric AE \"%s\" \"%s\" \"%s\"",
             refPath, testPath, comparePath);
    snprintf(cmdMontage, sizeof(cmdMontage),
             "magick montage \"%s\" \"%s\" \"%s\" -tile 3x1 -geometry +0+0 \"%s\"",
             refPath, testPath, comparePath, montagePath);
    int ignored = system(cmdCompare);
    ignored = system(cmdMontage);
    (void)ignored;
    if (outMontage && cap > 0) {
        strncpy(outMontage, montagePath, cap - 1);
        outMontage[cap - 1] = '\0';
    }
    return 1;
}

static void
smoke_test_openImage(const char *path)
{
    if (!path || !*path) {
        return;
    }
    char absolutePath[PATH_MAX];
    if (path[0] == '/' || path[0] == '\\' || path[1] == ':') {
        strutil_strlcpy(absolutePath, sizeof(absolutePath), path);
    } else {
        char cwd[PATH_MAX];
        if (!debugger_platform_getCurrentDir(cwd, sizeof(cwd)) ||
            !debugger_platform_pathJoin(absolutePath, sizeof(absolutePath), cwd, path)) {
            strutil_strlcpy(absolutePath, sizeof(absolutePath), path);
        }
    }
    char url[PATH_MAX + 16];
    strutil_join2Trunc(url, sizeof(url), "file://", absolutePath);
    if (SDL_OpenURL(url) != 0) {
        SDL_OpenURL(absolutePath);
    }
}

int
smoke_test_finishScreenCompare(void)
{
    if (smoke_test_onPresentMode && smoke_test_presentState.count) {
        debug_error("smoke-on-present: %u presentations still awaiting full scanout",
                    smoke_test_presentState.count);
        return 1;
    }
    if (smoke_test_onPresentMode && (smoke_test_presentFailed ||
        smoke_test_presentFrames != smoke_test_presentExpected)) {
        debug_error("smoke-on-present: compared %llu of %llu reference presentations",
                    (unsigned long long)smoke_test_presentFrames,
                    (unsigned long long)smoke_test_presentExpected);
        return 1;
    }
    if (smoke_test_compareFailures >= smoke_test_threshold) {
        debug_error("smoke-test: screen compare failed with %d mismatched frames (threshold %d)",
                    smoke_test_compareFailures, smoke_test_threshold);
        return 1;
    }
    if (smoke_test_compareFailures > 0) {
        debug_printf("smoke-test: screen compare tolerated %d mismatched frames (threshold %d)",
                     smoke_test_compareFailures, smoke_test_threshold);
    }
    return 0;
}

static int
smoke_test_compareFrame(uint64_t frame, const uint8_t *data, int width, int height, size_t pitch)
{
    char diffPath[PATH_MAX];
    char montagePath[PATH_MAX];
    diffPath[0] = '\0';
    montagePath[0] = '\0';
    char name[64];
    snprintf(name, sizeof(name), "%llu.png", (unsigned long long)frame);
    char path[PATH_MAX];
    if (!debugger_platform_pathJoin(path, sizeof(path), smoke_test_folder, name)) {
        smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
        smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
        if (smoke_test_openOnFail && montagePath[0]) {
            smoke_test_openImage(montagePath);
        }
        debug_printf("Smoke test failed at frame #%llu (%s)", (unsigned long long)frame,
                     montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
        return 1;
    }
    if (smoke_test_onPresentMode && frame == 1 && !smoke_test_prefetch) {
        smoke_test_prefetch = smoke_prefetch_start(smoke_test_folder, smoke_test_presentExpected);
    }
    smoke_prefetch_result_t reference;
    if (!smoke_prefetch_take(smoke_test_prefetch, frame, &reference)) {
        reference = smoke_prefetch_load(path);
    }
    if (reference.stage == SMOKE_PREFETCH_STAT_ERROR) {
        if (reference.fileError == ENOENT) {
            if (smoke_test_onPresentMode) {
                debug_error("smoke-on-present: missing reference presentation %llu", (unsigned long long)frame);
                return 1;
            }
            return smoke_test_finishScreenCompare() != 0 ? 1 : 2;
        }
        debug_error("smoke-test: stat failed for %s", path);
        smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
        smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
        if (smoke_test_openOnFail && montagePath[0]) {
            smoke_test_openImage(montagePath);
        }
        debug_printf("Smoke test failed at frame #%llu (%s)", (unsigned long long)frame,
                     montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
        return 1;
    }
    if (reference.stage == SMOKE_PREFETCH_DECODE_ERROR) {
        debug_error("smoke-test: IMG_Load failed: %s", reference.error);
        smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
        smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
        if (smoke_test_openOnFail && montagePath[0]) {
            smoke_test_openImage(montagePath);
        }
        debug_printf("Smoke test failed at frame #%llu (%s)", (unsigned long long)frame,
                     montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
        return 1;
    }
    SDL_Surface *converted = reference.surface;
    if (!converted) {
        debug_error("smoke-test: SDL_ConvertSurfaceFormat failed: %s", reference.error);
        smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
        smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
        if (smoke_test_openOnFail && montagePath[0]) {
            smoke_test_openImage(montagePath);
        }
        debug_printf("Smoke test failed at frame #%llu (%s)", (unsigned long long)frame,
                     montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
        return 1;
    }
    int fail = 0;
    if (SDL_MUSTLOCK(converted)) {
        if (SDL_LockSurface(converted) != 0) {
            debug_error("smoke-test: SDL_LockSurface failed: %s", SDL_GetError());
            smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
            smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
            if (smoke_test_openOnFail && montagePath[0]) {
                smoke_test_openImage(montagePath);
            }
            debug_printf("Smoke test failed at frame #%llu (%s)", (unsigned long long)frame,
                         montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
            SDL_FreeSurface(converted);
            return 1;
        }
    }
    if (converted->w != width || converted->h != height) {
        fail = 1;
    } else {
        fail = !smoke_pixels_equal((const uint8_t *)converted->pixels, (size_t)converted->pitch,
                                   data, pitch, width, height,
                                   &smoke_test_ignoreRows, &smoke_test_ignoreColumns);
    }
    if (SDL_MUSTLOCK(converted)) {
        SDL_UnlockSurface(converted);
    }
    SDL_FreeSurface(converted);
    if (fail) {
        smoke_test_writeDiffImage(frame, data, width, height, pitch, diffPath, sizeof(diffPath));
        smoke_test_writeDiffScript(frame, path, montagePath, sizeof(montagePath));
        if (smoke_test_openOnFail && montagePath[0]) {
            smoke_test_openImage(montagePath);
        }
        smoke_test_compareFailures++;
        debug_printf("Smoke test mismatch at frame #%llu (%s)", (unsigned long long)frame,
                     montagePath[0] ? montagePath : (diffPath[0] ? diffPath : "diff unavailable"));
        if (smoke_test_compareFailures >= smoke_test_threshold) {
            debug_error("smoke-test: screen compare failed with %d mismatched frames (threshold %d)",
                        smoke_test_compareFailures, smoke_test_threshold);
            return 1;
        }
        return 0;
    }
    return 0;
}

int
smoke_test_captureFrame(uint64_t frame, int videoAvailable)
{
    if (smoke_test_presentFailed) {
        return 1;
    }
    if (!smoke_test_enabled || !smoke_test_captureEnabled) {
        return 0;
    }
    if (smoke_test_onPresentMode) {
        unsigned flags = 0;
        int presentResult = smoke_present_take(&smoke_test_presentState, frame, videoAvailable, &flags);
        if (presentResult < 0) {
            printf("smoke-on-present: required scanout unavailable at frame #%llu\n",
                   (unsigned long long)frame);
            smoke_test_presentFailed = 1;
            return 1;
        }
        if (!presentResult) {
            return 0;
        }
        frame = ++smoke_test_presentFrames;
        if (flags & SMOKE_PRESENT_TRACKED) {
            if (!smoke_test_skipMetadataAnnounced) {
                smoke_test_skipMetadataAnnounced = 1;
                printf("smoke-test: skip locations available\n");
            }
            if (flags & SMOKE_PRESENT_LATE) {
                printf("smoke-test: skipped presentation #%llu\n", (unsigned long long)frame);
            }
        }
        if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE && frame > smoke_test_presentExpected) {
            debug_error("smoke-on-present: unexpected extra presentation %llu", (unsigned long long)frame);
            return 1;
        }
    } else if (smoke_test_frameBase > 0) {
        if (frame <= smoke_test_frameBase) {
            return 0;
        }
        frame -= smoke_test_frameBase;
    }
    const uint8_t *data = NULL;
    int width = 0;
    int height = 0;
    size_t pitch = 0;
    if (!libretro_host_getFrame(&data, &width, &height, &pitch)) {
        if (smoke_test_onPresentMode) {
            debug_error("smoke-on-present: no video frame for presentation");
            smoke_test_presentFailed = 1;
            return 1;
        }
        return 0;
    }
    /* The guest runs again only after the compare or recording has consumed these pixels. */
    if (smoke_test_onPresentMode && smoke_test_capturePendingCallback &&
        !smoke_test_presentState.count) {
        smoke_test_capturePendingCallback(0);
    }
    if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE) {
        return smoke_test_compareFrame(frame, data, width, height, pitch);
    }
    char name[64];
    snprintf(name, sizeof(name), "%llu.png", (unsigned long long)frame);
    char path[PATH_MAX];
    if (!debugger_platform_pathJoin(path, sizeof(path), smoke_test_folder, name)) {
        return 0;
    }
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormatFrom(
        (void *)data, width, height, 32, (int)pitch, SDL_PIXELFORMAT_XRGB8888);
    if (!surface) {
        debug_error("smoke-test: SDL_CreateRGBSurfaceWithFormatFrom failed: %s", SDL_GetError());
        return 0;
    }
    if (IMG_SavePNG(surface, path) != 0) {
        debug_error("smoke-test: IMG_SavePNG failed: %s", IMG_GetError());
        SDL_FreeSurface(surface);
        return 1;
    }
    if (smoke_test_presentIndex) {
        rewind(smoke_test_presentIndex);
        fprintf(smoke_test_presentIndex, "E9K-PRESENT-2 %020llu\n", (unsigned long long)smoke_test_presentFrames);
        if (fflush(smoke_test_presentIndex) != 0) {
            debug_error("smoke-on-present: cannot update presentation index");
            SDL_FreeSurface(surface);
            return 1;
        }
    }
    SDL_FreeSurface(surface);
    return 0;
}

void
smoke_test_setAudioFormat(int sampleRate, int channels)
{
    if (sampleRate > 0) {
        smoke_test_audioSampleRate = sampleRate;
    }
    if (channels > 0) {
        smoke_test_audioChannels = channels;
    }
    smoke_test_audioFormatSet = 1;
    if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE &&
        smoke_test_audioIn &&
        smoke_test_audioExpectedBytes > 0) {
        long cur = ftell(smoke_test_audioIn);
        if (cur >= SMOKE_TEST_WAV_HEADER_SIZE) {
            uint8_t header[SMOKE_TEST_WAV_HEADER_SIZE];
            if (fseek(smoke_test_audioIn, 0, SEEK_SET) == 0 &&
                fread(header, 1, sizeof(header), smoke_test_audioIn) == sizeof(header)) {
                uint32_t expectedRate = smoke_test_readLe32(header + 24);
                if (expectedRate != (uint32_t)smoke_test_audioSampleRate) {
                    debug_error("smoke-test: expected audio sample rate %u, got %d",
                                expectedRate, smoke_test_audioSampleRate);
                    smoke_test_audioFailed = 1;
                }
            }
            fseek(smoke_test_audioIn, cur, SEEK_SET);
        }
    }
}

int
smoke_test_captureAudio(const int16_t *data, size_t frames)
{
    if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE && smoke_test_noAudio) {
        return 0;
    }
    if (!smoke_test_enabled || !smoke_test_captureEnabled || !data || frames == 0) {
        return smoke_test_audioFailed ? 1 : 0;
    }
    if (frames > SIZE_MAX / (2u * sizeof(int16_t))) {
        debug_error("smoke-test: audio capture too large");
        smoke_test_audioFailed = 1;
        return 1;
    }
    size_t bytes = frames * 2u * sizeof(int16_t);
    if (smoke_test_mode == SMOKE_TEST_MODE_RECORD ||
        smoke_test_mode == SMOKE_TEST_MODE_REMAKE) {
        if (!smoke_test_audioOut) {
            debug_error("smoke-test: audio output is not open");
            smoke_test_audioFailed = 1;
            return 1;
        }
        if (fwrite(data, 1, bytes, smoke_test_audioOut) != bytes) {
            debug_error("smoke-test: failed to write audio");
            smoke_test_audioFailed = 1;
            return 1;
        }
        smoke_test_audioBytesWritten += bytes;
        return 0;
    }
    if (smoke_test_mode != SMOKE_TEST_MODE_COMPARE) {
        return smoke_test_audioFailed ? 1 : 0;
    }
    if (!smoke_test_audioIn) {
        if (!smoke_test_audioCompareOpened) {
            return 0;
        }
        debug_error("smoke-test: expected audio is not open");
        smoke_test_audioFailed = 1;
        return 1;
    }
    if (smoke_test_audioBytesRead + bytes > smoke_test_audioExpectedBytes) {
        if (smoke_test_audioBytesRead >= smoke_test_audioExpectedBytes) {
            return 0;
        }
        bytes = (size_t)(smoke_test_audioExpectedBytes - smoke_test_audioBytesRead);
    }
    enum { kCompareBytes = 4096 };
    uint8_t expected[kCompareBytes];
    const uint8_t *actual = (const uint8_t *)data;
    size_t pos = 0;
    while (pos < bytes) {
        size_t chunk = bytes - pos;
        if (chunk > kCompareBytes) {
            chunk = kCompareBytes;
        }
        if (fread(expected, 1, chunk, smoke_test_audioIn) != chunk) {
            debug_error("smoke-test: failed to read expected audio");
            smoke_test_audioFailed = 1;
            return 1;
        }
        for (size_t i = 0; i < chunk; ++i) {
            if (expected[i] != actual[pos + i]) {
                debug_error("smoke-test: audio mismatch at byte %llu",
                            (unsigned long long)(smoke_test_audioBytesRead + pos + i));
                smoke_test_audioFailed = 1;
                return 1;
            }
        }
        pos += chunk;
    }
    smoke_test_audioBytesRead += bytes;
    return 0;
}

int
smoke_test_finishAudioCompare(void)
{
    if (smoke_test_mode == SMOKE_TEST_MODE_COMPARE && smoke_test_noAudio) {
        return 0;
    }
    if (!smoke_test_enabled) {
        return 0;
    }
    if (smoke_test_audioFailed) {
        return 1;
    }
    if (smoke_test_mode != SMOKE_TEST_MODE_COMPARE) {
        return 0;
    }
    if (!smoke_test_audioCompareOpened) {
        return 0;
    }
    if (!smoke_test_audioIn) {
        debug_error("smoke-test: expected audio was not opened");
        smoke_test_audioFailed = 1;
        return 1;
    }
    if (smoke_test_audioBytesRead != smoke_test_audioExpectedBytes) {
        debug_error("smoke-test: audio mismatch at byte %llu (expected audio has %llu more bytes)",
                    (unsigned long long)smoke_test_audioBytesRead,
                    (unsigned long long)(smoke_test_audioExpectedBytes - smoke_test_audioBytesRead));
        smoke_test_audioFailed = 1;
        return 1;
    }
    return 0;
}

void
smoke_test_captureDiskRead(const char *line, uint64_t frame)
{
    static unsigned long long readIndex = 0;
    unsigned disk, file, start, size;
    int consumed = 0;
    if (!debugger.smokeDiskFramesPath[0] ||
        sscanf(line, "Disk layout: disk=%u file=%u start=%u size=%u%n",
               &disk, &file, &start, &size, &consumed) != 4 ||
        line[consumed] || !size) {
        return;
    }
    ++readIndex;
    const uint8_t *data = NULL;
    int width = 0, height = 0;
    size_t pitch = 0;
    if (!libretro_host_getFrame(&data, &width, &height, &pitch)) {
        printf("smoke-disk: screen unavailable for read=%llu\n", readIndex);
        return;
    }
    char name[64];
    char path[PATH_MAX];
    snprintf(name, sizeof(name), "%llu.png", readIndex);
    if (!debugger_platform_pathJoin(path, sizeof(path), debugger.smokeDiskFramesPath, name)) {
        printf("smoke-disk: image path too long for read=%llu\n", readIndex);
        return;
    }
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormatFrom(
        (void *)data, width, height, 32, (int)pitch, SDL_PIXELFORMAT_XRGB8888);
    if (!surface) {
        printf("smoke-disk: screen creation failed: %s\n", SDL_GetError());
        return;
    }
    int result = IMG_SavePNG(surface, path);
    SDL_FreeSurface(surface);
    if (result != 0) {
        printf("smoke-disk: image save failed: %s\n", IMG_GetError());
        return;
    }
    printf("smoke-disk: read=%llu frame=%llu disk=%u file=%u start=%u size=%u image=%s\n",
           readIndex, (unsigned long long)frame, disk, file, start, size, path);
    fflush(stdout);
}
