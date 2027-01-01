/* SPDX-License-Identifier: MIT */
/* Minimal zero-VNDK vendor libutils.so shim for Android 15+ sphal namespace.
 * Links strictly against LLNDK libc.so (zero VNDK/libbase/libc++ dependency). */

#include <stdint.h>
#include <time.h>

__attribute__((visibility("default")))
int64_t systemTime(int clock)
{
    clockid_t cid = CLOCK_MONOTONIC;
    if (clock == 0) cid = CLOCK_REALTIME;
    else if (clock == 2) cid = CLOCK_PROCESS_CPUTIME_ID;
    else if (clock == 3) cid = CLOCK_THREAD_CPUTIME_ID;
    else if (clock == 4) cid = CLOCK_BOOTTIME;
    struct timespec ts;
    if (clock_gettime(cid, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}
