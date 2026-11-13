/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include "smoke_present.h"
#include <assert.h>
#include <stdio.h>

int
main(void)
{
    smoke_present_t state;
    smoke_present_reset(&state);
    assert(!smoke_present_take(&state, 1, 1, NULL));
    assert(smoke_present_mark(&state, 10, 0, 0));
    assert(!smoke_present_take(&state, 10, 1, NULL));
    assert(smoke_present_take(&state, 11, 1, NULL));
    assert(!smoke_present_take(&state, 13, 1, NULL));
    assert(!smoke_present_take(&state, 100, 1, NULL));
    assert(smoke_present_mark(&state, 100, 0, 0));
    assert(smoke_present_mark(&state, 101, 0, 0));
    assert(smoke_present_take(&state, 101, 1, NULL));
    assert(smoke_present_take(&state, 102, 1, NULL));
    assert(!smoke_present_take(&state, 104, 1, NULL));
    assert(smoke_present_mark(&state, 110, 0, 0));
    assert(!smoke_present_mark(&state, 110, 0, 0));
    smoke_present_reset(&state);
    assert(!smoke_present_take(&state, 112, 1, NULL));
    assert(smoke_present_mark(&state, 120, 0, 0));
    assert(smoke_present_mark(&state, 121, 0, 0));
    assert(!smoke_present_mark(&state, 122, 0, 0));
    smoke_present_reset(&state);
    assert(smoke_present_mark(&state, 200, 1, 0));
    assert(!smoke_present_take(&state, 201, 1, NULL));
    assert(smoke_present_take(&state, 202, 1, NULL));
    assert(!smoke_present_take(&state, 203, 1, NULL));
    assert(smoke_present_mark(&state, 210, 1, 0));
    assert(!smoke_present_take(&state, 211, 1, NULL));
    assert(smoke_present_take(&state, 212, 1, NULL));
    assert(smoke_present_mark(&state, 212, 0, 0));
    assert(smoke_present_take(&state, 213, 1, NULL));
    smoke_present_reset(&state);
    unsigned flags = 0;
    assert(smoke_present_mark(&state, 300, 1, 7));
    assert(smoke_present_mark(&state, 301, 1, 5));
    assert(!smoke_present_take(&state, 301, 1, &flags));
    assert(smoke_present_take(&state, 302, 1, &flags) && flags == 7);
    assert(smoke_present_take(&state, 303, 1, &flags) && flags == 5);
    assert(smoke_present_mark(&state, 304, 1, 7));
    smoke_present_reset(&state);
    assert(!smoke_present_take(&state, 306, 1, &flags));
    smoke_present_reset(&state);
    assert(smoke_present_mark(&state, 400, 1, 7));
    assert(!smoke_present_mark(&state, 401, 0, 5));
    assert(state.count == 1 && state.lastMarker == 400);
    assert(smoke_present_take(&state, 402, 1, &flags) == 1 && flags == 7);
    assert(!smoke_present_take(&state, 403, 1, &flags));
    // A missing image is harmless before the deadline, but cannot satisfy it.
    assert(smoke_present_mark(&state, 410, 1, 5));
    assert(smoke_present_take(&state, 411, 0, &flags) == 0);
    assert(smoke_present_take(&state, 412, 0, &flags) == -1);
    assert(state.count == 1);
    assert(smoke_present_take(&state, 413, 1, &flags) == -1);
    smoke_present_reset(&state);
    assert(smoke_present_take(&state, 414, 0, &flags) == 0);
    puts("PASS: presentation scanout timing, held frames, queue reset and overflow");
    return 0;
}
