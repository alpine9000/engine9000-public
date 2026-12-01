#pragma once

#if E9K_ENABLE_REPACK

int
repack_export(const char *path);

void
repack_showDialog(void);

void
repack_requestReplay(const char *path);
int
repack_prepareReplay(void);
int
repack_isReplay(void);
const char *
repack_replayConfigPath(void);
const char *
repack_replayCorePath(void);
const char *
repack_originalUaePath(void);
int
repack_replayFinished(void);
void
repack_failReplay(void);
int
repack_replayFailed(void);
void
repack_cleanupReplay(void);

#endif
