/*
 * COPYRIGHT © 2026 Enable Software Pty Ltd - All Rights Reserved
 *
 * https://github.com/alpine9000/engine9000-public
 *
 * See COPYING for license details
 */

#include "smoke_pixels.h"
#include <assert.h>
#include <stdio.h>

static uint32_t smoke_pixels_test_seed = 9173;

static uint32_t
smoke_pixels_test_random(void)
{
    smoke_pixels_test_seed = smoke_pixels_test_seed * 1664525u + 1013904223u;
    return smoke_pixels_test_seed;
}

static int
smoke_pixels_test_ignored(const smoke_test_ranges_t *ranges, int value)
{
    for (int i = 0; i < ranges->count; ++i) {
        if (value >= ranges->ranges[i].start && value <= ranges->ranges[i].end) {
            return 1;
        }
    }
    return 0;
}

// Independent scalar oracle reproduces the original comparison semantics.
static int
smoke_pixels_test_reference(const uint8_t *a, size_t aPitch, const uint8_t *b,
                            size_t bPitch, int width, int height,
                            const smoke_test_ranges_t *rows, const smoke_test_ranges_t *columns)
{
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (smoke_pixels_test_ignored(rows, y) || smoke_pixels_test_ignored(columns, x)) {
                continue;
            }
            uint32_t pa;
            uint32_t pb;
            memcpy(&pa, a + (size_t)y * aPitch + (size_t)x * 4, 4);
            memcpy(&pb, b + (size_t)y * bPitch + (size_t)x * 4, 4);
            if ((pa & 0x00ffffffu) != (pb & 0x00ffffffu)) {
                return 0;
            }
        }
    }
    return 1;
}

int
main(void)
{
    uint8_t aStorage[8192];
    uint8_t bStorage[8192];
    uint8_t *a = aStorage + 1;
    uint8_t *b = bStorage + 3;
    for (int trial = 0; trial < 5000; ++trial) {
        int width = 1 + (int)(smoke_pixels_test_random() % 131);
        int height = 1 + (int)(smoke_pixels_test_random() % 13);
        size_t aPitch = (size_t)width * 4 + 3;
        size_t bPitch = (size_t)width * 4 + 7;
        smoke_test_ranges_t rows = {0};
        smoke_test_ranges_t columns = {0};
        columns.count = trial % (SMOKE_TEST_MAX_IGNORE_RANGES + 1);
        rows.count = trial % 5;
        for (int i = 0; i < columns.count; ++i) {
            columns.ranges[i].start = (int)(smoke_pixels_test_random() % (unsigned)(width + 20)) - 10;
            columns.ranges[i].end = columns.ranges[i].start + (int)(smoke_pixels_test_random() % 9);
        }
        for (int i = 0; i < rows.count; ++i) {
            rows.ranges[i].start = (int)(smoke_pixels_test_random() % (unsigned)(height + 4)) - 2;
            rows.ranges[i].end = rows.ranges[i].start + 1;
        }
        memset(aStorage, 0x35, sizeof(aStorage));
        memset(bStorage, 0x79, sizeof(bStorage));
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                uint32_t pixel = smoke_pixels_test_random();
                memcpy(a + (size_t)y * aPitch + (size_t)x * 4, &pixel, 4);
                pixel ^= 0xff000000u;
                memcpy(b + (size_t)y * bPitch + (size_t)x * 4, &pixel, 4);
            }
        }
        assert(smoke_pixels_equal(a, aPitch, b, bPitch, width, height, &rows, &columns));
        // Probe every column, including both span endpoints, with an RGB mismatch.
        int y = trial % height;
        for (int x = 0; x < width; ++x) {
            uint8_t *pixelAddress = b + (size_t)y * bPitch + (size_t)x * 4;
            uint32_t pixel;
            memcpy(&pixel, pixelAddress, 4);
            pixel ^= 1u << (trial % 24);
            memcpy(pixelAddress, &pixel, 4);
            assert(smoke_pixels_equal(a, aPitch, b, bPitch, width, height, &rows, &columns) ==
                   smoke_pixels_test_reference(a, aPitch, b, bPitch, width, height, &rows, &columns));
            pixel ^= 1u << (trial % 24);
            memcpy(pixelAddress, &pixel, 4);
        }
    }
    // The maximum number of disjoint ignored single columns leaves 65 spans.
    smoke_test_ranges_t rows = {0};
    smoke_test_ranges_t columns = {0};
    columns.count = SMOKE_TEST_MAX_IGNORE_RANGES;
    for (int i = 0; i < columns.count; ++i) {
        columns.ranges[i].start = columns.ranges[i].end = i * 2 + 1;
    }
    memset(aStorage, 0, sizeof(aStorage));
    memset(bStorage, 0, sizeof(bStorage));
    assert(smoke_pixels_equal(a, 516, b, 516, 129, 1, &rows, &columns));
    uint32_t mismatch = 1;
    memcpy(b + 128 * 4, &mismatch, 4);
    assert(!smoke_pixels_equal(a, 516, b, 516, 129, 1, &rows, &columns));
    columns.ranges[0].start = 0;
    columns.ranges[0].end = 128;
    assert(smoke_pixels_equal(a, 516, b, 516, 129, 1, &rows, &columns));
    puts("Smoke pixel comparison tests passed.");
    return 0;
}
