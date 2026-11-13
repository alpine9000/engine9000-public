/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include "smoke_present.h"
#include <string.h>

void
smoke_present_reset(smoke_present_t *state)
{
    memset(state, 0, sizeof(*state));
}

int
smoke_present_mark(smoke_present_t *state, uint64_t frame, int skipNextVideo, unsigned flags)
{
    if (state->count == 2 || (state->hasMarker && frame <= state->lastMarker)) {
        return 0;
    }
    uint64_t dueFrame = frame + (skipNextVideo ? 2 : 1);
    if (state->count && dueFrame <= state->dueFrames[state->count - 1]) {
        return 0;
    }
    state->lastMarker = frame;
    state->hasMarker = 1;
    // The core identifies whether the next video predates this presentation.
    state->flags[state->count] = flags;
    state->dueFrames[state->count++] = dueFrame;
    return 1;
}

int
smoke_present_take(smoke_present_t *state, uint64_t frame, int videoAvailable, unsigned *flags)
{
    if (!state->count || frame < state->dueFrames[0]) {
        return 0;
    }
    if (frame != state->dueFrames[0] || !videoAvailable) {
        return -1;
    }
    if (flags) {
        *flags = state->flags[0];
    }
    if (--state->count) {
        state->flags[0] = state->flags[1];
        state->dueFrames[0] = state->dueFrames[1];
    }
    return 1;
}
