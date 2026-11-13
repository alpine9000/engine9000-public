/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#pragma once

#include <stdint.h>

#define SMOKE_PRESENT_LATE 2u
#define SMOKE_PRESENT_TRACKED 4u

typedef struct smoke_present
{
    uint64_t dueFrames[2];
    unsigned flags[2];
    uint64_t lastMarker;
    unsigned count;
    int hasMarker;
} smoke_present_t;

void
smoke_present_reset(smoke_present_t *state);

int
smoke_present_mark(smoke_present_t *state, uint64_t frame, int skipNextVideo, unsigned flags);

// Returns 1 for a complete scanout, 0 when none is due, or -1 if it was lost.
int
smoke_present_take(smoke_present_t *state, uint64_t frame, int videoAvailable, unsigned *flags);
