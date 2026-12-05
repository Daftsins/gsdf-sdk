// SPDX-License-Identifier: Apache-2.0
// The audio-thread guard's API: a plain C interface, shared by every platform's implementation
// (macOS today: sdk/tests/rtguard/mac/rtguard.c). Armed for ONE thread; every allocation, free, lock
// and file call that thread makes while armed is counted.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct gsdf_rt_counts {
  long malloc_calls;
  long free_calls;
  long lock_calls;
  long file_calls;
};

// Count the calling thread's calls from now on.
void gsdf_rtguard_arm(void);
// Stop counting.
void gsdf_rtguard_disarm(void);
// Totals since the process started (never reset: a test reads differences).
void gsdf_rtguard_counts(struct gsdf_rt_counts* out);
// The first counted call's return addresses (innermost first); returns how many were stored,
// at most n. Valid after disarm.
int gsdf_rtguard_first(void** pcs, int n);

// Forget the recorded first violation (after the harness's own self-check).
void gsdf_rtguard_clear_first(void);

#ifdef __cplusplus
}
#endif
