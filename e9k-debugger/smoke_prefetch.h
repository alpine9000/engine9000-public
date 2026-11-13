/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#pragma once

#include <SDL.h>
#include <stdint.h>

typedef struct smoke_prefetch smoke_prefetch_t;

typedef enum smoke_prefetch_stage
{
    SMOKE_PREFETCH_SUCCESS = 0,
    SMOKE_PREFETCH_STAT_ERROR,
    SMOKE_PREFETCH_DECODE_ERROR,
    SMOKE_PREFETCH_CONVERSION_ERROR
} smoke_prefetch_stage_t;

typedef struct smoke_prefetch_result
{
    SDL_Surface *surface;
    smoke_prefetch_stage_t stage;
    int fileError;
    char error[256];
} smoke_prefetch_result_t;

smoke_prefetch_result_t
smoke_prefetch_load(const char *path);

smoke_prefetch_t *
smoke_prefetch_start(const char *folder, uint64_t frames);

int
smoke_prefetch_take(smoke_prefetch_t *queue, uint64_t frame, smoke_prefetch_result_t *result);

void
smoke_prefetch_stop(smoke_prefetch_t *queue);
