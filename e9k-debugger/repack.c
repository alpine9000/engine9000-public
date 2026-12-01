#if E9K_ENABLE_REPACK
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "repack.h"
#include "config.h"
#include "debugger.h"
#include "e9ui.h"
#include "input_record.h"
#include "libretro_host.h"
#include "platform.h"
#include "runtime.h"
#include "strutil.h"
#include "target.h"

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "deps/miniz/miniz.h"

typedef struct repack_context
{
    mz_zip_archive zip;
    char uaeDir[PATH_MAX];
    unsigned assetCount;
    const char *importRoot;
    struct stat ancestors[64];
} repack_context_t;

static char repack_requestedPath[PATH_MAX];
static char repack_replayRoot[PATH_MAX];
static char repack_configPath[PATH_MAX];
static char repack_corePath[PATH_MAX];
static char repack_originalPath[PATH_MAX];
static uint64_t repack_endFrame;
static int repack_replayActive;
static int repack_failed;
static int repack_segmentClock;
static unsigned repack_endSegment;
static uint64_t repack_endSegmentFrame;

static int
repack_convertPath(char *out, size_t capacity, const char *path, int toUtf8)
{
#ifdef _WIN32
    WCHAR wide[PATH_MAX];
    UINT sourceCodePage = toUtf8 ? CP_ACP : CP_UTF8;
    UINT destinationCodePage = toUtf8 ? CP_UTF8 : GetACP();
    BOOL substituted = FALSE;
    if (!MultiByteToWideChar(sourceCodePage, MB_ERR_INVALID_CHARS, path, -1, wide, PATH_MAX) ||
        !WideCharToMultiByte(destinationCodePage, destinationCodePage == CP_UTF8 ? 0 : WC_NO_BEST_FIT_CHARS,
                             wide, -1, out, (int)capacity, NULL,
                             destinationCodePage == CP_UTF8 ? NULL : &substituted) || substituted) {
        printf("repack: cannot convert filename: %s\n", path);
        return 0;
    }
#else
    (void)toUtf8;
    if (strlen(path) >= capacity) {
        return 0;
    }
    strcpy(out, path);
#endif
    return 1;
}

static int
repack_addFile(repack_context_t *pack, const char *name, const char *source)
{
    char archiveName[PATH_MAX * 4];
    char sourcePath[PATH_MAX * 4];
    return repack_convertPath(archiveName, sizeof(archiveName), name, 1) &&
           repack_convertPath(sourcePath, sizeof(sourcePath), source, 1) &&
           mz_zip_writer_add_file(&pack->zip, archiveName, sourcePath, NULL, 0, MZ_BEST_SPEED);
}

static int
repack_safeName(const char *name)
{
    if (!*name || *name == '/') {
        return 0;
    }
    const char *part = name;
    for (const char *p = name; ; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c && (c < 32 || c == 127 || c == '\\' || c == ':' || c == '*' || c == '?' ||
                  c == '"' || c == '<' || c == '>' || c == '|')) {
            return 0;
        }
        if (!c || c == '/') {
            size_t length = (size_t)(p - part);
            if (!length || part[length - 1] == '.' || part[length - 1] == ' ') {
                return 0;
            }
            char stem[5] = {0};
            size_t n = 0;
            while (n < length && n < 4 && part[n] != '.') {
                stem[n] = (char)toupper((unsigned char)part[n]);
                ++n;
            }
            if (!strcmp(stem, "CON") || !strcmp(stem, "PRN") || !strcmp(stem, "AUX") ||
                !strcmp(stem, "NUL") ||
                ((!strncmp(stem, "COM", 3) || !strncmp(stem, "LPT", 3)) &&
                 stem[3] >= '1' && stem[3] <= '9')) {
                return 0;
            }
            if (!c || !p[1]) {
                return 1;
            }
            part = p + 1;
        }
    }
}

static int
repack_joinPath(char *out, size_t capacity, const char *directory, const char *name)
{
    if (!debugger_platform_pathJoin(out, capacity, directory, name)) {
        printf("repack: cannot join path %s / %s (capacity %zu)\n", directory, name, capacity);
        return 0;
    }
    for (char *p = out; *p; ++p) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    return 1;
}

static int
repack_replaceFile(const char *source, const char *destination)
{
#ifdef _WIN32
    if (!MoveFileExA(source, destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        printf("repack: cannot replace %s (Windows error %lu)\n", destination, (unsigned long)GetLastError());
        return 0;
    }
#else
    if (rename(source, destination) != 0) {
        printf("repack: cannot replace %s: %s\n", destination, strerror(errno));
        return 0;
    }
#endif
    return 1;
}

static const char *
repack_basename(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            name = p + 1;
        }
    }
    return name;
}

static int
repack_addTree(repack_context_t *pack, const char *source, const char *name, unsigned depth)
{
    struct stat info;
    if (stat(source, &info) != 0 || depth >= 64) {
        printf("repack: cannot read %s (or directory nesting is too deep)\n", source);
        return 0;
    }
    if (S_ISREG(info.st_mode)) {
        if (!repack_addFile(pack, name, source)) {
            printf("repack: failed to archive %s\n", source);
            return 0;
        }
        return 1;
    }
    if (!S_ISDIR(info.st_mode)) {
        printf("repack: unsupported file type: %s\n", source);
        return 0;
    }
    for (unsigned i = 0; i < depth; ++i) {
        if (info.st_ino != 0 && info.st_dev == pack->ancestors[i].st_dev &&
            info.st_ino == pack->ancestors[i].st_ino) {
            printf("repack: directory cycle at %s\n", source);
            return 0;
        }
    }
    pack->ancestors[depth] = info;
    char directoryName[PATH_MAX];
    size_t length = strlen(name);
    if (length + 2 > sizeof(directoryName)) {
        return 0;
    }
    memcpy(directoryName, name, length);
    directoryName[length] = '/';
    directoryName[length + 1] = '\0';
    char archiveName[PATH_MAX * 4];
    if (!repack_convertPath(archiveName, sizeof(archiveName), directoryName, 1) ||
        !mz_zip_writer_add_mem(&pack->zip, archiveName, "", 0, 0)) {
        return 0;
    }
    DIR *dir = opendir(source);
    if (!dir) {
        printf("repack: cannot open directory %s: %s\n", source, strerror(errno));
        return 0;
    }
    int ok = 1;
    struct dirent *entry;
    while (ok && (entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        char childSource[PATH_MAX];
        char childName[PATH_MAX];
        ok = repack_joinPath(childSource, sizeof(childSource), source, entry->d_name) &&
             repack_joinPath(childName, sizeof(childName), name, entry->d_name) &&
             repack_addTree(pack, childSource, childName, depth + 1);
    }
    closedir(dir);
    return ok;
}

static int
repack_addStream(repack_context_t *pack, const char *name, FILE *stream)
{
    if (fflush(stream) != 0 || ferror(stream)) {
        return 0;
    }
    long length = ftell(stream);
    if (length < 0 || fseek(stream, 0, SEEK_SET) != 0) {
        return 0;
    }
    return mz_zip_writer_add_cfile(&pack->zip, name, stream, (mz_uint64)length,
                                  NULL, NULL, 0, MZ_BEST_SPEED, NULL, 0, NULL, 0);
}

static int
repack_addAsset(repack_context_t *pack, const char *value, char *out, size_t capacity)
{
    if (pack->importRoot) {
        char localPath[PATH_MAX];
        struct stat info;
        return repack_convertPath(localPath, sizeof(localPath), value, 0) &&
               repack_safeName(localPath) &&
               repack_joinPath(out, capacity, pack->importRoot, localPath) &&
               stat(out, &info) == 0 && (S_ISREG(info.st_mode) || S_ISDIR(info.st_mode));
    }
    char source[PATH_MAX];
    struct stat info;
    if (!debugger_platform_expandHomePath(source, sizeof(source), value)) {
        return 0;
    }
    if (stat(source, &info) != 0) {
        if (debugger_platform_pathIsAbsolute(value)) {
            printf("repack: missing UAE dependency: %s (%s)\n", source, strerror(errno));
            return 0;
        }
        if (!repack_joinPath(source, sizeof(source), pack->uaeDir, value)) {
            return 0;
        }
        if (stat(source, &info) != 0) {
            if (!repack_joinPath(source, sizeof(source), debugger.libretro.systemDir, value) ||
                stat(source, &info) != 0) {
                printf("repack: missing UAE dependency: %s\n", value);
                return 0;
            }
        }
    }
    char assetDir[64];
    snprintf(assetDir, sizeof(assetDir), "media/%u", pack->assetCount++);
    const char *base = S_ISDIR(info.st_mode) ? "drive" : repack_basename(source);
    if (!repack_joinPath(out, capacity, assetDir, base)) {
        return 0;
    }
    return repack_addTree(pack, source, out, 0);
}

static char *
repack_fieldAfter(char *value, char separator, int count)
{
    int quoted = 0;
    for (char *p = value; *p; ++p) {
        if (quoted && *p == '\\' && (p[1] == '\\' || p[1] == '"')) {
            ++p;
        } else if (*p == '"') {
            quoted = !quoted;
        } else if (!quoted && *p == separator && --count == 0) {
            return p + 1;
        }
    }
    return NULL;
}

static int
repack_writeUaeLine(repack_context_t *pack, FILE *out, char *line)
{
    char *equals = strchr(line, '=');
    if (!equals || line[0] == ';' || line[0] == '#') {
        return fputs(line, out) >= 0;
    }
    char key[128];
    char *keyStart = line;
    while (isspace((unsigned char)*keyStart)) {
        ++keyStart;
    }
    size_t keyLength = (size_t)(equals - keyStart);
    while (keyLength && isspace((unsigned char)keyStart[keyLength - 1])) {
        --keyLength;
    }
    if (keyLength >= sizeof(key)) {
        return 0;
    }
    memcpy(key, keyStart, keyLength);
    key[keyLength] = '\0';
    char *value = equals + 1;
    while (*value == ' ' || *value == '\t') {
        ++value;
    }
    char *start = NULL;
    int mount = 0;
    if (!strcmp(key, "filesystem2")) {
        start = repack_fieldAfter(value, ':', 2);
        mount = 1;
    } else if (!strcmp(key, "hardfile2")) {
        start = repack_fieldAfter(value, ':', 1);
        mount = 1;
    } else if (!strncmp(key, "uaehf", 5) && isdigit((unsigned char)key[5])) {
        int directory = !strncmp(value, "dir,", 4);
        start = repack_fieldAfter(value, ':', directory ? 2 : 1);
        mount = 1;
    } else if ((!strncmp(key, "floppy", 6) && strlen(key) == 7 && isdigit((unsigned char)key[6])) ||
               !strcmp(key, "kickstart_rom_file") || !strcmp(key, "kickstart_ext_rom_file") ||
               !strcmp(key, "kickstart_ext_rom_file2") || !strcmp(key, "flash_file") ||
               !strcmp(key, "cart_file") || !strcmp(key, "rtc_file")) {
        start = value;
    } else if (!strcmp(key, "filesystem") || !strcmp(key, "hardfile") ||
               !strncmp(key, "cdimage", 7) || !strcmp(key, "config_hardware_path") ||
               !strcmp(key, "config_host_path")) {
        printf("repack: unsupported UAE dependency setting: %s\n", key);
        return 0;
    }
    if (!start) {
        if (mount) {
            printf("repack: malformed mount: %s\n", key);
            return 0;
        }
        return fputs(line, out) >= 0;
    }
    while (*start == ' ' || *start == '\t') {
        ++start;
    }
    int quoted = *start == '"';
    if (quoted) {
        ++start;
    }
    char *end = start;
    while (*end && *end != '\r' && *end != '\n' &&
           !(quoted && *end == '"') && !(!quoted && mount && *end == ',')) {
        if (quoted && *end == '\\' && (end[1] == '\\' || end[1] == '"')) {
            ++end;
        }
        ++end;
    }
    if (quoted && *end != '"') {
        return 0;
    }
    if (end == start) {
        return fputs(line, out) >= 0;
    }
    char decoded[PATH_MAX];
    size_t length = 0;
    for (const char *p = start; p < end; ++p) {
        if (quoted && *p == '\\' && p + 1 < end && (p[1] == '\\' || p[1] == '"')) {
            ++p;
        }
        if (length + 1 >= sizeof(decoded)) {
            printf("repack: UAE dependency path exceeds export limit\n");
            return 0;
        }
        decoded[length++] = *p;
    }
    decoded[length] = '\0';
    char packaged[PATH_MAX];
    int ok = repack_addAsset(pack, decoded, packaged, sizeof(packaged));
    if (!ok) {
        return 0;
    }
    char encoded[PATH_MAX * 4];
    const char *replacement = packaged;
    if (!pack->importRoot) {
        if (!repack_convertPath(encoded, sizeof(encoded), packaged, 1)) {
            return 0;
        }
        replacement = encoded;
    }
    return fwrite(line, 1, (size_t)(start - line), out) == (size_t)(start - line) &&
           (!(mount && !quoted) || fputc('"', out) != EOF) &&
           fputs(replacement, out) >= 0 &&
           (!(mount && !quoted) || fputc('"', out) != EOF) && fputs(end, out) >= 0;
}

static int
repack_addUae(repack_context_t *pack)
{
    const char *path = libretro_host_getRomPath();
    const char *base = repack_basename(path);
    size_t length = (size_t)(base - path);
    if (length >= sizeof(pack->uaeDir)) {
        return 0;
    }
    memcpy(pack->uaeDir, path, length);
    pack->uaeDir[length] = '\0';
    if (!length) {
        strutil_strlcpy(pack->uaeDir, sizeof(pack->uaeDir), ".");
    }
    FILE *in = fopen(path, "r");
    if (!in) {
        printf("repack: cannot open UAE file %s: %s\n", path, strerror(errno));
    }
    FILE *out = tmpfile();
    if (!out) {
        printf("repack: cannot create UAE workspace: %s\n", strerror(errno));
    }
    int ok = in && out;
    if (ok) {
        ok = repack_addFile(pack, "original.uae", path);
        char line[16384];
        while (ok && fgets(line, sizeof(line), in)) {
            if (!strchr(line, '\n') && !feof(in)) {
                printf("repack: UAE line exceeds export limit\n");
                ok = 0;
                break;
            }
            ok = repack_writeUaeLine(pack, out, line);
        }
        if (ferror(in)) {
            ok = 0;
        }
        size_t count = 0;
        const struct retro_core_option_v2_definition *defs = libretro_host_getCoreOptionDefinitions(&count);
        for (size_t i = 0; ok && i < count; ++i) {
            const char *value = libretro_host_getCoreOptionValue(defs[i].key);
            if (value) {
                fprintf(out, "\n%s=%s\n", defs[i].key, value);
            }
        }
        if (ok) {
            ok = repack_addStream(pack, "session.uae", out);
        }
    }
    if (in) {
        fclose(in);
    }
    if (out) {
        fclose(out);
    }
    return ok;
}

int
repack_export(const char *path)
{
    char zipPath[PATH_MAX];
    size_t length = strlen(path);
    if (length < 4 || SDL_strcasecmp(path + length - 4, ".zip")) {
        if (length + sizeof(".zip") > sizeof(zipPath)) {
            printf("repack: export filename is too long: %s\n", path);
            return 0;
        }
        memcpy(zipPath, path, length);
        memcpy(zipPath + length, ".zip", sizeof(".zip"));
        path = zipPath;
    }
    const char *inputs;
    size_t inputSize;
    if (target->coreIndex != TARGET_AMIGA || !libretro_host_isRunning() ||
        !input_record_getSessionData(&inputs, &inputSize)) {
        printf("repack: export requires a running, recorded Amiga session outside playback or loading\n");
        return 0;
    }
    repack_context_t *pack = calloc(1, sizeof(*pack));
    FILE *archive = tmpfile();
    if (!pack || !archive) {
        printf("repack: cannot create archive workspace: %s\n", strerror(errno));
        free(pack);
        if (archive) {
            fclose(archive);
        }
        return 0;
    }
    int ok = mz_zip_writer_init_cfile(&pack->zip, archive, 0);
    if (ok) {
        ok = mz_zip_writer_add_mem(&pack->zip, "inputs.e9k", inputs, inputSize, MZ_BEST_SPEED) &&
             repack_addUae(pack) &&
             repack_addTree(pack, debugger.libretro.systemDir, "system", 0);
    }
    FILE *config = tmpfile();
    if (ok && config) {
        config_persistConfig(config);
        ok = repack_addStream(pack, "debugger-original.cfg", config);
    } else {
        ok = 0;
    }
    if (config) {
        fclose(config);
    }
    if (ok && debugger.libretro.exePath[0]) {
        char symbolName[PATH_MAX];
        ok = repack_joinPath(symbolName, sizeof(symbolName), "symbols",
                                         repack_basename(debugger.libretro.exePath)) &&
             repack_addTree(pack, debugger.libretro.exePath, symbolName, 0);
    }
    const char *core = libretro_host_getCorePath();
    char coreName[PATH_MAX];
    if (ok) {
        ok = repack_joinPath(coreName, sizeof(coreName), "core", repack_basename(core)) &&
             repack_addTree(pack, core, coreName, 0);
    }
    FILE *notes = tmpfile();
    if (ok && notes) {
        unsigned segment;
        uint64_t segmentFrame;
        if (input_record_repackGetPosition(debugger.frameCounter, &segment, &segmentFrame)) {
            fprintf(notes, "Repack clock: %u %llu\n", segment, (unsigned long long)segmentFrame);
        }
        fprintf(notes,
                "Engine9000 repack package v1\n\n"
                "Export frame: %llu\nInput log bytes: %zu\nCore source: %s\n"
                "UAE source: %s\n\n"
                "Replay automatically with a matching Engine9000 executable:\n"
                "e9k-debugger --repack=/path/to/repack.zip\n\n"
                "The loader extracts a fresh temporary session, loads the packaged core,\n"
                "relocates media/configuration paths and pauses at the export frame for inspection.\n"
                "The packaged core must be compatible with this OS, architecture and debugger API.\n\n"
                "This first version records inputs in memory from session initialization.\n"
                "Media, BIOS and configuration are copied at export time, not at boot.\n"
                "Saves are excluded; replay starts with an empty saves directory.\n"
                "Disk writes, disk swaps, resets, rewind, state loads and debugger edits can prevent\n"
                "exact replay. Host clock and initial saved-state capture are not yet controlled.\n"
                "The temporary session is removed on exit; the original ZIP is unchanged.\n"
                "Directory symlinks are copied as contents.\n",
                (unsigned long long)input_record_getSessionFrame(debugger.frameCounter), inputSize, core, libretro_host_getRomPath());
        ok = repack_addStream(pack, "README.txt", notes);
    } else {
        ok = 0;
    }
    if (notes) {
        fclose(notes);
    }
    if (ok) {
        ok = mz_zip_writer_finalize_archive(&pack->zip);
    }
    if (!ok) {
        mz_zip_error error = mz_zip_get_last_error(&pack->zip);
        if (error != MZ_ZIP_NO_ERROR) {
            printf("repack: archive creation failed: %s\n", mz_zip_get_error_string(error));
        }
    }
    mz_zip_writer_end(&pack->zip);
    if (ok) {
        ok = fflush(archive) == 0 && fseek(archive, 0, SEEK_SET) == 0;
        char temporaryPath[PATH_MAX];
        size_t pathLength = strlen(path);
        const char suffix[] = ".partial";
        if (pathLength + sizeof(suffix) > sizeof(temporaryPath)) {
            ok = 0;
        } else {
            memcpy(temporaryPath, path, pathLength);
            memcpy(temporaryPath + pathLength, suffix, sizeof(suffix));
        }
        FILE *out = ok ? fopen(temporaryPath, "wbx") : NULL;
        if (!out) {
            printf("repack: cannot create output staging file for %s: %s\n", path, strerror(errno));
            ok = 0;
        } else {
            char buffer[65536];
            size_t count;
            while (ok && (count = fread(buffer, 1, sizeof(buffer), archive)) != 0) {
                ok = fwrite(buffer, 1, count, out) == count;
            }
            if (ferror(archive)) {
                ok = 0;
            }
            if (fclose(out) != 0) {
                ok = 0;
            }
            if (ok) {
                ok = repack_replaceFile(temporaryPath, path);
            }
            if (!ok) {
                remove(temporaryPath);
            }
        }
    }
    fclose(archive);
    free(pack);
    printf("repack: %s: %s\n", ok ? "exported" : "export failed", path);
    return ok;
}

void
repack_showDialog(void)
{
    if (target->coreIndex != TARGET_AMIGA || !libretro_host_isRunning() || input_record_isPlayback()) {
        e9ui_showTransientMessage("REPACK EXPORT REQUIRES AN AMIGA SESSION");
        return;
    }
    const char *filters[] = { "*.zip" };
    const char *path = platform_saveFileDialog("Export repack package", "repack.zip",
                                               1, filters, "ZIP archive");
    if (path && *path) {
        int ok = repack_export(path);
        e9ui_showTransientMessage(ok ? "REPACK PACKAGE EXPORTED" : "REPACK EXPORT FAILED - SEE LOG");
    }
    runtime_resetFrameTiming();
}

void
repack_requestReplay(const char *path)
{
    strutil_strlcpy(repack_requestedPath, sizeof(repack_requestedPath), path);
}

int
repack_isReplay(void)
{
    return repack_replayActive;
}

const char *
repack_replayConfigPath(void)
{
    return repack_replayActive ? repack_configPath : NULL;
}

const char *
repack_replayCorePath(void)
{
    return repack_replayActive ? repack_corePath : NULL;
}

const char *
repack_originalUaePath(void)
{
    return repack_replayActive ? repack_originalPath : NULL;
}

int
repack_replayFinished(void)
{
    if (repack_segmentClock) {
        unsigned segment;
        uint64_t segmentFrame;
        return repack_replayActive &&
               input_record_repackGetPosition(debugger.frameCounter, &segment, &segmentFrame) &&
               segment == repack_endSegment && segmentFrame >= repack_endSegmentFrame;
    }
    return repack_replayActive && debugger.frameCounter >= repack_endFrame;
}

void
repack_failReplay(void)
{
    repack_failed = 1;
}

int
repack_replayFailed(void)
{
    return repack_failed;
}

static int
repack_removeTree(const char *path)
{
    struct stat info;
#ifdef _WIN32
    if (stat(path, &info) != 0) {
#else
    if (lstat(path, &info) != 0) {
#endif
        return 0;
    }
    if (!S_ISDIR(info.st_mode)) {
        return remove(path) == 0;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        return 0;
    }
    int ok = 1;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        char child[PATH_MAX];
        if (!repack_joinPath(child, sizeof(child), path, entry->d_name) ||
            !repack_removeTree(child)) {
            ok = 0;
        }
    }
    closedir(dir);
    return debugger_platform_removeDir(path) && ok;
}

void
repack_cleanupReplay(void)
{
    repack_replayActive = 0;
    if (repack_replayRoot[0] && !repack_removeTree(repack_replayRoot)) {
        printf("repack: could not completely remove temporary folder %s\n", repack_replayRoot);
    }
    repack_replayRoot[0] = '\0';
    repack_requestedPath[0] = '\0';
    repack_configPath[0] = '\0';
    repack_corePath[0] = '\0';
    repack_originalPath[0] = '\0';
    repack_endFrame = 0;
    repack_segmentClock = 0;
    repack_endSegment = 0;
    repack_endSegmentFrame = 0;
}

static int
repack_extract(mz_zip_archive *zip)
{
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(zip); ++i) {
        mz_zip_archive_file_stat entry;
        if (!mz_zip_reader_file_stat(zip, i, &entry) ||
            mz_zip_reader_get_filename(zip, i, NULL, 0) > sizeof(entry.m_filename) ||
            !repack_safeName(entry.m_filename) || entry.m_is_encrypted || !entry.m_is_supported) {
            printf("repack: invalid or unsupported ZIP entry\n");
            return 0;
        }
        unsigned type = (entry.m_external_attr >> 16) & 0170000;
        if (type && type != 0100000 && type != 0040000) {
            printf("repack: links and special files are not supported\n");
            return 0;
        }
        char path[PATH_MAX];
        char localName[PATH_MAX];
        if (!repack_convertPath(localName, sizeof(localName), entry.m_filename, 0) ||
            !repack_safeName(localName) ||
            !repack_joinPath(path, sizeof(path), repack_replayRoot, localName)) {
            return 0;
        }
        for (char *p = path + strlen(repack_replayRoot) + 1; *p; ++p) {
            if (*p == '/') {
                *p = '\0';
                int ok = debugger_platform_makeDir(path);
                *p = '/';
                if (!ok) {
                    return 0;
                }
            }
        }
        if (entry.m_is_directory) {
            if (!debugger_platform_makeDir(path)) {
                return 0;
            }
        } else {
            FILE *file = fopen(path, "wbx");
            if (!file) {
                printf("repack: duplicate or unwritable ZIP entry: %s\n", entry.m_filename);
                return 0;
            }
            int ok = mz_zip_reader_extract_to_cfile(zip, i, file, 0);
            if (fclose(file) != 0) {
                ok = 0;
            }
            if (!ok) {
                printf("repack: failed to extract %s\n", entry.m_filename);
                return 0;
            }
        }
    }
    return 1;
}

static FILE *
repack_openExtracted(const char *name, const char *mode)
{
    char path[PATH_MAX];
    if (!repack_joinPath(path, sizeof(path), repack_replayRoot, name)) {
        return NULL;
    }
    return fopen(path, mode);
}

static int
repack_findSingleFile(const char *folder, char *out, size_t cap, int required)
{
    char path[PATH_MAX];
    if (!repack_joinPath(path, sizeof(path), repack_replayRoot, folder)) {
        return 0;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        return !required && errno == ENOENT;
    }
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        struct stat info;
        if (!repack_joinPath(out, cap, path, entry->d_name) ||
            stat(out, &info) != 0 || !S_ISREG(info.st_mode)) {
            count = 2;
            break;
        }
        ++count;
    }
    closedir(dir);
    return count == 1 || (!required && count == 0);
}

static int
repack_readEndFrame(void)
{
    FILE *file = repack_openExtracted("README.txt", "rb");
    if (!file) {
        return 0;
    }
    char line[16384];
    int found = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned segment;
        unsigned long long segmentFrame;
        if (sscanf(line, "Repack clock: %u %llu", &segment, &segmentFrame) == 2) {
            repack_segmentClock = 1;
            repack_endSegment = segment;
            repack_endSegmentFrame = segmentFrame;
            continue;
        }
        const char prefix[] = "Export frame: ";
        if (strncmp(line, prefix, sizeof(prefix) - 1)) {
            continue;
        }
        char *start = line + sizeof(prefix) - 1;
        char *end;
        errno = 0;
        unsigned long long frame = strtoull(start, &end, 10);
        if (!isdigit((unsigned char)*start) || errno || end == start ||
            (*end && *end != '\r' && *end != '\n')) {
            break;
        }
        repack_endFrame = (uint64_t)frame;
        found = 1;
        break;
    }
    fclose(file);
    return found;
}

static int
repack_selectCore(void)
{
#if defined(_WIN32)
    const char *extension = ".dll";
    const char *packagedCore = "system/ami9000.dll";
#elif defined(__APPLE__)
    const char *extension = ".dylib";
    const char *packagedCore = "system/ami9000.dylib";
#else
    const char *extension = ".so";
    const char *packagedCore = "system/ami9000.so";
#endif
    const char *suffix = strrchr(repack_corePath, '.');
    if (!suffix || !SDL_strcasecmp(suffix, extension) ||
        (SDL_strcasecmp(suffix, ".dll") && SDL_strcasecmp(suffix, ".dylib") && SDL_strcasecmp(suffix, ".so"))) {
        return 1;
    }
    char candidate[PATH_MAX];
    struct stat info;
    if (!repack_joinPath(candidate, sizeof(candidate), repack_replayRoot, packagedCore)) {
        return 0;
    }
    if (stat(candidate, &info) == 0 && S_ISREG(info.st_mode)) {
        strutil_strlcpy(repack_corePath, sizeof(repack_corePath), candidate);
        printf("repack: using matching core from packaged system: %s\n", repack_corePath);
        return 1;
    }
    const char *localCore = target_getByIndex(TARGET_AMIGA)->defaultCorePath();
    if (stat(localCore, &info) != 0 || !S_ISREG(info.st_mode)) {
        printf("repack: no matching packaged core; local core missing: %s\n", localCore);
        return 0;
    }
    strutil_strlcpy(repack_corePath, sizeof(repack_corePath), localCore);
    printf("repack: package core is for another platform; using local core: %s\n", repack_corePath);
    return 1;
}

static int
repack_prepareConfig(char *uaePath, size_t uaeCap)
{
    FILE *in = repack_openExtracted("debugger-original.cfg", "rb");
    FILE *out = repack_openExtracted("_replay/debugger.cfg", "wbx");
    if (!in || !out) {
        if (in) {
            fclose(in);
        }
        if (out) {
            fclose(out);
        }
        return 0;
    }
    char romName[PATH_MAX] = "session.uae";
    char symbol[PATH_MAX] = "";
    int ok = repack_findSingleFile("symbols", symbol, sizeof(symbol), 0);
    char line[16384];
    while (ok && fgets(line, sizeof(line), in)) {
        if (!strchr(line, '\n') && !feof(in)) {
            ok = 0;
            break;
        }
        const char prefix[] = "comp.config.amiga.rom=";
        if (!strncmp(line, prefix, sizeof(prefix) - 1)) {
            line[strcspn(line, "\r\n")] = '\0';
            strutil_strlcpy(romName, sizeof(romName), repack_basename(line + sizeof(prefix) - 1));
        }
        if (!strncmp(line, "comp.config.neogeo.", sizeof("comp.config.neogeo.") - 1) ||
            !strncmp(line, "comp.config.megadrive.", sizeof("comp.config.megadrive.") - 1) ||
            !strncmp(line, "comp.settings.", sizeof("comp.settings.") - 1) ||
            !strncmp(line, "comp.config.amiga.rom=", sizeof("comp.config.amiga.rom=") - 1) ||
            !strncmp(line, "comp.config.amiga.elf=", sizeof("comp.config.amiga.elf=") - 1) ||
            !strncmp(line, "comp.config.amiga.bios=", sizeof("comp.config.amiga.bios=") - 1) ||
            !strncmp(line, "comp.config.amiga.saves=", sizeof("comp.config.amiga.saves=") - 1) ||
            !strncmp(line, "comp.config.amiga.source=", sizeof("comp.config.amiga.source=") - 1)) {
            continue;
        }
        fputs(line, out);
    }
    if (!repack_safeName(romName) || strchr(romName, '/') ||
        !repack_joinPath(uaePath, uaeCap, repack_replayRoot, "_replay") ) {
        ok = 0;
    }
    char directory[PATH_MAX];
    strutil_strlcpy(directory, sizeof(directory), uaePath);
    if (ok) {
        ok = repack_joinPath(uaePath, uaeCap, directory, romName);
    }
    if (ok) {
        e9k_libretro_config_t *cfg = &debugger.cliConfig.amiga.libretro;
        strutil_strlcpy(cfg->romPath, sizeof(cfg->romPath), uaePath);
        strutil_strlcpy(cfg->exePath, sizeof(cfg->exePath), symbol);
        ok = repack_joinPath(cfg->systemDir, sizeof(cfg->systemDir), repack_replayRoot, "system") &&
             repack_joinPath(cfg->saveDir, sizeof(cfg->saveDir), directory, "saves") &&
             debugger_platform_makeDir(cfg->saveDir) &&
             repack_joinPath(debugger.playbackPath, sizeof(debugger.playbackPath), repack_replayRoot, "inputs.e9k");
        fprintf(out, "\ncomp.config.core_system=0\ncomp.config.amiga.rom=%s\n"
                     "comp.config.amiga.elf=%s\ncomp.config.amiga.bios=%s\n"
                     "comp.config.amiga.saves=%s\ncomp.config.amiga.source=\n",
                     cfg->romPath, symbol, cfg->systemDir, cfg->saveDir);
    }
    if (ferror(in) || ferror(out)) {
        ok = 0;
    }
    fclose(in);
    if (fclose(out) != 0) {
        ok = 0;
    }
    return ok;
}

int
repack_prepareReplay(void)
{
    repack_failed = 0;
    if (!repack_requestedPath[0]) {
        return 1;
    }
    mz_zip_archive zip = {0};
    char archivePath[PATH_MAX * 4];
    if (!repack_convertPath(archivePath, sizeof(archivePath), repack_requestedPath, 1) ||
        !mz_zip_reader_init_file(&zip, archivePath, 0)) {
        printf("repack: cannot open ZIP: %s\n", repack_requestedPath);
        return 0;
    }
    int ok = debugger_platform_makeTempDir(repack_replayRoot, sizeof(repack_replayRoot));
    if (!ok) {
        repack_replayRoot[0] = '\0';
    } else {
        ok = repack_extract(&zip);
    }
    mz_zip_reader_end(&zip);
    char generatedDir[PATH_MAX];
    struct stat info;
    if (ok) {
        ok = repack_joinPath(generatedDir, sizeof(generatedDir), repack_replayRoot, "_replay") &&
             stat(generatedDir, &info) != 0 && errno == ENOENT && debugger_platform_makeDir(generatedDir) &&
             repack_joinPath(repack_configPath, sizeof(repack_configPath), generatedDir, "debugger.cfg") &&
             repack_joinPath(repack_originalPath, sizeof(repack_originalPath), repack_replayRoot, "original.uae") &&
             stat(repack_originalPath, &info) == 0 && S_ISREG(info.st_mode) &&
             repack_readEndFrame() &&
             repack_findSingleFile("core", repack_corePath, sizeof(repack_corePath), 1) &&
             repack_selectCore();
    }
    char uaePath[PATH_MAX] = "";
    if (ok) {
        ok = repack_prepareConfig(uaePath, sizeof(uaePath));
    }
    if (ok) {
        FILE *in = repack_openExtracted("session.uae", "rb");
        FILE *out = fopen(uaePath, "wbx");
        ok = in && out;
        repack_context_t *pack = calloc(1, sizeof(*pack));
        if (!pack) {
            ok = 0;
        } else {
            pack->importRoot = repack_replayRoot;
            char line[16384];
            while (ok && fgets(line, sizeof(line), in)) {
                if (!strchr(line, '\n') && !feof(in)) {
                    ok = 0;
                    break;
                }
                ok = repack_writeUaeLine(pack, out, line);
            }
            free(pack);
        }
        if (in) {
            ok = !ferror(in) && ok;
            fclose(in);
        }
        if (out && fclose(out) != 0) {
            ok = 0;
        }
    }
    if (ok) {
        FILE *inputs = repack_openExtracted("inputs.e9k", "rb");
        char header[32];
        ok = inputs && fgets(header, sizeof(header), inputs) &&
             (repack_segmentClock ? (!strcmp(header, "E9K_REPACK_INPUT_V2\n") ||
                                    !strcmp(header, "E9K_REPACK_INPUT_V3\n")) :
                                    !strcmp(header, "E9K_INPUT_V1\n"));
        if (inputs) {
            fclose(inputs);
        }
        ok = ok && stat(debugger.cliConfig.amiga.libretro.systemDir, &info) == 0 && S_ISDIR(info.st_mode) &&
             stat(debugger.cliConfig.amiga.libretro.saveDir, &info) == 0 && S_ISDIR(info.st_mode);
    }
    if (!ok) {
        printf("repack: invalid or incomplete repack package\n");
        repack_cleanupReplay();
        return 0;
    }
    debugger.cliCoreSystemOverride = 1;
    debugger.cliTargetIndex = TARGET_AMIGA;
    debugger.cliDisableRollingRecord = 1;
    repack_replayActive = 1;
    printf("repack: replaying %s through frame %llu\n", repack_requestedPath,
           (unsigned long long)repack_endFrame);
    printf("repack: temporary session: %s\n", repack_replayRoot);
    return 1;
}

#endif
