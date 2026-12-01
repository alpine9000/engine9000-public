#include "sysconfig.h"
#include "sysdeps.h"
#include "options.h"
#include "events.h"
#include "custom.h"
#include "e9k_checkpoint.h"
#include "e9k_frame_timing.h"

#include <stdio.h>
#include <string.h>

#define E9K_FRAME_TIMING_SITES 128

typedef struct {
    uint64_t phaseCycles;
    uint64_t pollCycles;
    uint64_t blitCycles;
    uint64_t busStallCycles;
    uint64_t pollBusStallCycles;
    uint64_t nastyCycles;
    uint64_t pollNastyCycles;
    unsigned firstRaster;
    int seen;
    unsigned polls;
    unsigned blits;
} e9k_frame_timing_phase_t;

typedef struct {
    uint64_t cycles;
    uint64_t longest;
    unsigned pc;
    unsigned phase;
    unsigned count;
} e9k_frame_timing_site_t;

static e9k_frame_timing_phase_t e9k_frame_timing_phases[E9K_CHECKPOINT_COUNT];
static e9k_frame_timing_site_t e9k_frame_timing_sites[E9K_FRAME_TIMING_SITES];
static unsigned e9k_frame_timing_siteCount;
static int e9k_frame_timing_requested;
static int e9k_frame_timing_enabled;
static int e9k_frame_timing_siteOverflow;
static int e9k_frame_timing_phase = -1;
static unsigned e9k_frame_timing_frame;
static unsigned e9k_frame_timing_startLine;
static uint64_t e9k_frame_timing_phaseStart;
static uint64_t e9k_frame_timing_pollStart;
static unsigned e9k_frame_timing_pollPc;
static int e9k_frame_timing_pollPhase;
static uint64_t e9k_frame_timing_blitStartCycle;
static int e9k_frame_timing_blitPhase;

static uint64_t
e9k_frame_timing_now(void)
{
    return get_cycles();
}

void
e9k_frame_timing_setRequested(int enabled)
{
    if (!enabled) {
        e9k_frame_timing_setCapture(0);
    }
    e9k_frame_timing_requested = enabled;
}

void
e9k_frame_timing_setCapture(int enabled)
{
    if (!e9k_frame_timing_requested || e9k_frame_timing_enabled == enabled) {
        return;
    }

    if (enabled) {
        printf("E9K-TIMING,1,%u,%d,%d\n", CYCLE_UNIT,
               currprefs.cpu_memory_cycle_exact, currprefs.blitter_cycle_exact);
    } else {
        for (unsigned i = 0; i < e9k_frame_timing_siteCount; ++i) {
            const e9k_frame_timing_site_t *site = &e9k_frame_timing_sites[i];
            printf("E9K-SITE,%u,%06x,%u,%llu,%llu\n", site->phase, site->pc, site->count,
                   (unsigned long long)site->cycles, (unsigned long long)site->longest);
        }
    }
    if (e9k_frame_timing_siteOverflow) {
        printf("E9K-TIMING,site-table-full\n");
    }
    e9k_frame_timing_siteOverflow = 0;
    e9k_frame_timing_siteCount = 0;
    memset(e9k_frame_timing_sites, 0, sizeof(e9k_frame_timing_sites));
    e9k_frame_timing_enabled = enabled;
    e9k_frame_timing_phase = -1;
    e9k_frame_timing_pollStart = 0;
    e9k_frame_timing_blitStartCycle = 0;
}

void
e9k_frame_timing_checkpoint(unsigned index)
{
    if (!e9k_frame_timing_enabled || index >= E9K_CHECKPOINT_COUNT) {
        return;
    }
    const uint64_t now = e9k_frame_timing_now();
    if (index == 0) {
        memset(e9k_frame_timing_phases, 0, sizeof(e9k_frame_timing_phases));
        e9k_frame_timing_pollStart = 0;
        e9k_frame_timing_blitStartCycle = 0;
        e9k_frame_timing_startLine = vpos;
    } else if (e9k_frame_timing_phase < 0) {
        return;
    } else {
        e9k_frame_timing_phases[e9k_frame_timing_phase].phaseCycles += now - e9k_frame_timing_phaseStart;
    }
    e9k_frame_timing_phase_t *phase = &e9k_frame_timing_phases[index];
    if (!phase->seen) {
        phase->firstRaster = vpos;
        phase->seen = 1;
    }
    e9k_frame_timing_phase = (int)index;
    e9k_frame_timing_phaseStart = now;
}

void
e9k_frame_timing_present(unsigned flags)
{
    if (!e9k_frame_timing_enabled || e9k_frame_timing_phase < 0) {
        return;
    }
    e9k_frame_timing_phases[e9k_frame_timing_phase].phaseCycles += e9k_frame_timing_now() - e9k_frame_timing_phaseStart;
    ++e9k_frame_timing_frame;
    for (unsigned i = 0; i < E9K_CHECKPOINT_COUNT; ++i) {
        const e9k_frame_timing_phase_t *phase = &e9k_frame_timing_phases[i];
        if (!phase->seen) {
            continue;
        }
        printf("E9K-PHASE,%u,%u,%u,%u,%u,%u,%llu,%u,%llu,%u,%llu,%llu,%llu,%llu,%llu\n",
               e9k_frame_timing_frame, flags, e9k_frame_timing_startLine,
               phase->firstRaster, vpos, i,
               (unsigned long long)phase->phaseCycles, phase->polls,
               (unsigned long long)phase->pollCycles, phase->blits,
               (unsigned long long)phase->blitCycles, (unsigned long long)phase->busStallCycles,
               (unsigned long long)phase->pollBusStallCycles,
               (unsigned long long)phase->nastyCycles,
               (unsigned long long)phase->pollNastyCycles);
    }
    e9k_frame_timing_phase = -1;
}

void
e9k_frame_timing_poll(unsigned pc, unsigned status)
{
    if (e9k_frame_timing_phase < 0) {
        return;
    }
    if (status & 0x4000) {
        if (e9k_frame_timing_pollStart == 0 || pc != e9k_frame_timing_pollPc) {
            e9k_frame_timing_pollStart = e9k_frame_timing_now();
            e9k_frame_timing_pollPc = pc;
            e9k_frame_timing_pollPhase = e9k_frame_timing_phase;
        }
        return;
    }
    if (e9k_frame_timing_pollStart == 0 || pc != e9k_frame_timing_pollPc) {
        return;
    }

    const uint64_t duration = e9k_frame_timing_now() - e9k_frame_timing_pollStart;
    e9k_frame_timing_pollStart = 0;
    const unsigned phase = e9k_frame_timing_pollPhase;
    e9k_frame_timing_phases[phase].pollCycles += duration;
    ++e9k_frame_timing_phases[phase].polls;

    unsigned i = 0;
    for (; i < e9k_frame_timing_siteCount; ++i) {
        if (e9k_frame_timing_sites[i].pc == pc && e9k_frame_timing_sites[i].phase == phase) {
            break;
        }
    }
    if (i == e9k_frame_timing_siteCount) {
        if (i >= E9K_FRAME_TIMING_SITES) {
            e9k_frame_timing_siteOverflow = 1;
            return;
        }
        ++e9k_frame_timing_siteCount;
    }
    e9k_frame_timing_site_t *site = &e9k_frame_timing_sites[i];
    site->pc = pc;
    site->phase = phase;
    site->cycles += duration;
    ++site->count;
    if (duration > site->longest) {
        site->longest = duration;
    }
}

void
e9k_frame_timing_blitBusStall(unsigned pc)
{
    if (e9k_frame_timing_phase < 0) {
        return;
    }
    e9k_frame_timing_phase_t *phase = &e9k_frame_timing_phases[e9k_frame_timing_phase];
    phase->busStallCycles += CYCLE_UNIT;
    if (e9k_frame_timing_pollStart && pc == e9k_frame_timing_pollPc) {
        phase->pollBusStallCycles += CYCLE_UNIT;
    }
}

void
e9k_frame_timing_blitNasty(unsigned cycles)
{
    if (e9k_frame_timing_phase < 0) {
        return;
    }
    e9k_frame_timing_phase_t *phase = &e9k_frame_timing_phases[e9k_frame_timing_phase];
    phase->nastyCycles += cycles;
    if (e9k_frame_timing_pollStart) {
        phase->pollNastyCycles += cycles;
    }
}

void
e9k_frame_timing_blitStart(void)
{
    if (e9k_frame_timing_phase < 0) {
        return;
    }
    const unsigned phase = e9k_frame_timing_phase;
    e9k_frame_timing_blitStartCycle = e9k_frame_timing_now();
    e9k_frame_timing_blitPhase = phase;
    ++e9k_frame_timing_phases[phase].blits;
}

void
e9k_frame_timing_blitDone(void)
{
    if (e9k_frame_timing_blitStartCycle == 0) {
        return;
    }
    const unsigned phase = e9k_frame_timing_blitPhase;
    e9k_frame_timing_phases[phase].blitCycles += e9k_frame_timing_now() - e9k_frame_timing_blitStartCycle;
    e9k_frame_timing_blitStartCycle = 0;
}
