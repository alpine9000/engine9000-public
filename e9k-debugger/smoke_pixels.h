/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#pragma once

#include "smoke_test.h"
#include <string.h>

static inline int
smoke_pixels_isIgnored(const smoke_test_ranges_t *ranges, int coordinate)
{
    for (int i = 0; i < ranges->count; ++i) {
        if (coordinate >= ranges->ranges[i].start && coordinate <= ranges->ranges[i].end) {
            return 1;
        }
    }
    return 0;
}

// Compare RGB only, preserving independent pitches and inclusive ignored ranges.
static inline int
smoke_pixels_equal(const uint8_t *expected, size_t expectedPitch,
                   const uint8_t *actual, size_t actualPitch, int width, int height,
                   const smoke_test_ranges_t *ignoreRows,
                   const smoke_test_ranges_t *ignoreColumns)
{
    // At most N ignored ranges can split a row into N + 1 compared spans.
    smoke_test_range_t spans[SMOKE_TEST_MAX_IGNORE_RANGES + 1];
    int spanCount = 0;
    int x = 0;
    while (x < width) {
        if (smoke_pixels_isIgnored(ignoreColumns, x)) {
            ++x;
            continue;
        }
        int start = x++;
        while (x < width && !smoke_pixels_isIgnored(ignoreColumns, x)) {
            ++x;
        }
        spans[spanCount].start = start;
        spans[spanCount++].end = x;
    }
    for (int y = 0; y < height; ++y) {
        if (smoke_pixels_isIgnored(ignoreRows, y)) {
            continue;
        }
        const uint8_t *expectedRow = expected + (size_t)y * expectedPitch;
        const uint8_t *actualRow = actual + (size_t)y * actualPitch;
        for (int span = 0; span < spanCount; ++span) {
            uint32_t difference = 0;
            // A branch-free reduction lets the compiler compare pixels in parallel.
            for (int column = spans[span].start; column < spans[span].end; ++column) {
                uint32_t expectedPixel;
                uint32_t actualPixel;
                memcpy(&expectedPixel, expectedRow + (size_t)column * 4, sizeof(expectedPixel));
                memcpy(&actualPixel, actualRow + (size_t)column * 4, sizeof(actualPixel));
                difference |= expectedPixel ^ actualPixel;
            }
            if (difference & 0x00ffffffu) {
                return 0;
            }
        }
    }
    return 1;
}
