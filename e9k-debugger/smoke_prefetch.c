/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include "smoke_prefetch.h"
#include <SDL_image.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

// Four queued surfaces, plus one being decoded and one owned by the consumer.
#define SMOKE_PREFETCH_CAPACITY 4

struct smoke_prefetch
{
    SDL_Thread *thread;
    SDL_mutex *mutex;
    SDL_cond *changed;
    char folder[PATH_MAX];
    uint64_t frames;
    uint64_t nextFrame;
    smoke_prefetch_result_t slots[SMOKE_PREFETCH_CAPACITY];
    int head;
    int count;
    int stop;
    int done;
};

smoke_prefetch_result_t
smoke_prefetch_load(const char *path)
{
    smoke_prefetch_result_t result = {0};
    struct stat info;
    if (stat(path, &info) != 0) {
        result.stage = SMOKE_PREFETCH_STAT_ERROR;
        result.fileError = errno;
        return result;
    }
    SDL_Surface *loaded = IMG_Load(path);
    if (!loaded) {
        result.stage = SMOKE_PREFETCH_DECODE_ERROR;
        SDL_strlcpy(result.error, IMG_GetError(), sizeof(result.error));
        return result;
    }
    result.surface = loaded;
    if (loaded->format->format != SDL_PIXELFORMAT_XRGB8888) {
        result.surface = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_XRGB8888, 0);
        if (!result.surface) {
            result.stage = SMOKE_PREFETCH_CONVERSION_ERROR;
            SDL_strlcpy(result.error, SDL_GetError(), sizeof(result.error));
        }
        SDL_FreeSurface(loaded);
    }
    return result;
}

static int
smoke_prefetch_worker(void *user)
{
    smoke_prefetch_t *queue = user;
    for (uint64_t frame = 1; frame <= queue->frames; ++frame) {
        SDL_LockMutex(queue->mutex);
        while (!queue->stop && queue->count == SMOKE_PREFETCH_CAPACITY) {
            SDL_CondWait(queue->changed, queue->mutex);
        }
        int stop = queue->stop;
        SDL_UnlockMutex(queue->mutex);
        if (stop) {
            break;
        }
        char path[PATH_MAX];
        size_t length = strlen(queue->folder);
        memcpy(path, queue->folder, length);
        path[length++] = '/';
        snprintf(path + length, sizeof(path) - length, "%llu.png", (unsigned long long)frame);
        smoke_prefetch_result_t result = smoke_prefetch_load(path);
        SDL_LockMutex(queue->mutex);
        if (queue->stop) {
            SDL_UnlockMutex(queue->mutex);
            SDL_FreeSurface(result.surface);
            break;
        }
        queue->slots[(queue->head + queue->count) % SMOKE_PREFETCH_CAPACITY] = result;
        ++queue->count;
        SDL_CondBroadcast(queue->changed);
        SDL_UnlockMutex(queue->mutex);
        if (result.stage) {
            break;
        }
    }
    SDL_LockMutex(queue->mutex);
    queue->done = 1;
    SDL_CondBroadcast(queue->changed);
    SDL_UnlockMutex(queue->mutex);
    return 0;
}

smoke_prefetch_t *
smoke_prefetch_start(const char *folder, uint64_t frames)
{
    // Leave room for a slash, the largest frame number, extension and terminator.
    if (!frames || strlen(folder) > PATH_MAX - 26) {
        return NULL;
    }
    smoke_prefetch_t *queue = SDL_calloc(1, sizeof(*queue));
    if (!queue) {
        return NULL;
    }
    SDL_strlcpy(queue->folder, folder, sizeof(queue->folder));
    queue->frames = frames;
    queue->nextFrame = 1;
    queue->mutex = SDL_CreateMutex();
    queue->changed = SDL_CreateCond();
    if (!queue->mutex || !queue->changed) {
        smoke_prefetch_stop(queue);
        return NULL;
    }
    queue->thread = SDL_CreateThread(smoke_prefetch_worker, "smoke-png", queue);
    if (!queue->thread) {
        smoke_prefetch_stop(queue);
        return NULL;
    }
    return queue;
}

int
smoke_prefetch_take(smoke_prefetch_t *queue, uint64_t frame, smoke_prefetch_result_t *result)
{
    if (!queue) {
        return 0;
    }
    SDL_LockMutex(queue->mutex);
    if (frame != queue->nextFrame) {
        SDL_UnlockMutex(queue->mutex);
        return 0;
    }
    while (!queue->count && !queue->done) {
        SDL_CondWait(queue->changed, queue->mutex);
    }
    if (!queue->count) {
        SDL_UnlockMutex(queue->mutex);
        return 0;
    }
    *result = queue->slots[queue->head];
    memset(&queue->slots[queue->head], 0, sizeof(queue->slots[queue->head]));
    queue->head = (queue->head + 1) % SMOKE_PREFETCH_CAPACITY;
    --queue->count;
    ++queue->nextFrame;
    SDL_CondBroadcast(queue->changed);
    SDL_UnlockMutex(queue->mutex);
    return 1;
}

void
smoke_prefetch_stop(smoke_prefetch_t *queue)
{
    if (!queue) {
        return;
    }
    if (queue->thread) {
        SDL_LockMutex(queue->mutex);
        queue->stop = 1;
        SDL_CondBroadcast(queue->changed);
        SDL_UnlockMutex(queue->mutex);
        SDL_WaitThread(queue->thread, NULL);
    }
    for (int i = 0; i < SMOKE_PREFETCH_CAPACITY; ++i) {
        SDL_FreeSurface(queue->slots[i].surface);
    }
    if (queue->changed) {
        SDL_DestroyCond(queue->changed);
    }
    if (queue->mutex) {
        SDL_DestroyMutex(queue->mutex);
    }
    SDL_free(queue);
}
