#pragma once

#if E9K_HACK_DEBUGGER_HOST
void e9k_frame_timing_setRequested(int enabled);
void e9k_frame_timing_setCapture(int enabled);
void e9k_frame_timing_checkpoint(unsigned index);
void e9k_frame_timing_present(unsigned flags);
void e9k_frame_timing_poll(unsigned pc, unsigned status);
void e9k_frame_timing_blitBusStall(unsigned pc);
void e9k_frame_timing_blitNasty(unsigned cycles);
void e9k_frame_timing_blitStart(void);
void e9k_frame_timing_blitDone(void);
#else
#define e9k_frame_timing_poll(pc, status) ((void)0)
#define e9k_frame_timing_blitBusStall(pc) ((void)0)
#define e9k_frame_timing_blitNasty(cycles) ((void)0)
#define e9k_frame_timing_blitStart() ((void)0)
#define e9k_frame_timing_blitDone() ((void)0)
#endif
