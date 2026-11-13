/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include "smoke_prefetch.h"
#include <SDL_image.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(void)
{
    assert(SDL_Init(0) == 0);
    assert(IMG_Init(IMG_INIT_PNG) & IMG_INIT_PNG);
    char folder[] = "/tmp/e9k-prefetch-test-XXXXXX";
    assert(mkdtemp(folder));
    char path[256];
    for (int i = 1; i <= 12; ++i) {
        SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 17, 9, 32, SDL_PIXELFORMAT_RGBA8888);
        assert(surface);
        SDL_FillRect(surface, NULL, SDL_MapRGBA(surface->format, (Uint8)i, 20, 30, 255));
        snprintf(path, sizeof(path), "%s/%d.png", folder, i);
        assert(IMG_SavePNG(surface, path) == 0);
        SDL_FreeSurface(surface);
    }
    smoke_prefetch_t *queue = smoke_prefetch_start(folder, 14);
    assert(queue);
    smoke_prefetch_result_t result;
    assert(!smoke_prefetch_take(queue, 2, &result));
    for (int i = 1; i <= 12; ++i) {
        assert(smoke_prefetch_take(queue, (uint64_t)i, &result));
        assert(result.stage == SMOKE_PREFETCH_SUCCESS && result.surface);
        assert(result.surface->format->format == SDL_PIXELFORMAT_XRGB8888);
        assert(result.surface->w == 17 && result.surface->h == 9);
        Uint8 red, green, blue;
        SDL_GetRGB(*(Uint32 *)result.surface->pixels, result.surface->format, &red, &green, &blue);
        assert(red == i && green == 20 && blue == 30);
        SDL_FreeSurface(result.surface);
    }
    assert(smoke_prefetch_take(queue, 13, &result));
    assert(result.stage == SMOKE_PREFETCH_STAT_ERROR && result.fileError == ENOENT && !result.surface);
    assert(!smoke_prefetch_take(queue, 14, &result));
    smoke_prefetch_stop(queue);
    snprintf(path, sizeof(path), "%s/2.png", folder);
    FILE *file = fopen(path, "w");
    assert(file);
    fputs("corrupt png", file);
    fclose(file);
    queue = smoke_prefetch_start(folder, 12);
    assert(queue);
    assert(smoke_prefetch_take(queue, 1, &result));
    SDL_FreeSurface(result.surface);
    assert(smoke_prefetch_take(queue, 2, &result));
    assert(result.stage == SMOKE_PREFETCH_DECODE_ERROR && result.error[0] && !result.surface);
    smoke_prefetch_stop(queue);
    // Cancellation both during decoding and with a full queue must join and free.
    for (int i = 0; i < 20; ++i) {
        queue = smoke_prefetch_start(folder, 1);
        assert(queue);
        smoke_prefetch_stop(queue);
    }
    snprintf(path, sizeof(path), "%s/2.png", folder);
    assert(unlink(path) == 0);
    snprintf(path, sizeof(path), "%s/1.png", folder);
    SDL_Surface *surface = IMG_Load(path);
    assert(surface);
    snprintf(path, sizeof(path), "%s/2.png", folder);
    assert(IMG_SavePNG(surface, path) == 0);
    SDL_FreeSurface(surface);
    queue = smoke_prefetch_start(folder, 12);
    assert(queue);
    SDL_Delay(30);
    smoke_prefetch_stop(queue);
    queue = smoke_prefetch_start(folder, 1);
    assert(smoke_prefetch_take(queue, 1, &result));
    SDL_FreeSurface(result.surface);
    assert(!smoke_prefetch_take(queue, 2, &result));
    smoke_prefetch_stop(queue);
    assert(!smoke_prefetch_start(folder, 0));
    smoke_prefetch_stop(NULL);
    for (int i = 1; i <= 12; ++i) {
        snprintf(path, sizeof(path), "%s/%d.png", folder, i);
        assert(unlink(path) == 0);
    }
    assert(rmdir(folder) == 0);
    IMG_Quit();
    SDL_Quit();
    printf("Smoke prefetch ordering, decode, errors, exhaustion and cancellation tests passed.\n");
    return 0;
}
