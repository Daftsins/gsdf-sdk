// SPDX-License-Identifier: Apache-2.0
// The audio-thread guard for macOS: dyld interposing.
//
// This library is linked into the test executable; dyld applies the interpose tuples below at
// launch to every image in the process, so no DYLD_INSERT_LIBRARIES is needed. Counting is armed
// for one thread (the caller of arm). Rules for this file:
//  - nothing here may call an interposed function while armed (no printf, no malloc);
//  - no thread_local: its first access can itself call malloc, so the armed thread is compared
//    through pthread_self(), which allocates nothing.
#include <gsdf/testing/rtguard.h>

#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc/malloc.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

// DYLD_INTERPOSE as Apple's dyld-interposing.h defines it (that header is not in the SDK's public
// include path): a (replacement, replacee) pair in the __DATA,__interpose section.
#define DYLD_INTERPOSE(_replacement, _replacee)                                           \
  __attribute__((used)) static struct {                                                   \
    const void* replacement;                                                              \
    const void* replacee;                                                                 \
  } _interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = {            \
      (const void*)(unsigned long)&_replacement, (const void*)(unsigned long)&_replacee};

// Frames kept for the first violation: enough to see wrapper, DSP and test frames.
#define kMaxFrames 24

static _Atomic uintptr_t g_armed;  // pthread_self() of the armed thread; 0 = disarmed
static _Atomic long g_malloc, g_free, g_lock, g_file;
static _Atomic int g_haveFirst;
static void* g_first[kMaxFrames];
static _Atomic int g_firstCount;

void gsdf_rtguard_arm(void) {
  atomic_store(&g_armed, (uintptr_t)pthread_self());
}
void gsdf_rtguard_disarm(void) { atomic_store(&g_armed, 0); }
void gsdf_rtguard_counts(struct gsdf_rt_counts* o) {
  o->malloc_calls = atomic_load(&g_malloc);
  o->free_calls = atomic_load(&g_free);
  o->lock_calls = atomic_load(&g_lock);
  o->file_calls = atomic_load(&g_file);
}
int gsdf_rtguard_first(void** pcs, int n) {
  int k = atomic_load(&g_firstCount);
  if (k > n) k = n;
  for (int i = 0; i < k; ++i) pcs[i] = g_first[i];
  return k;
}

void gsdf_rtguard_clear_first(void) {
  atomic_store(&g_firstCount, 0);
  atomic_store(&g_haveFirst, 0);
}

static inline int armedHere(void) {
  uintptr_t a = atomic_load_explicit(&g_armed, memory_order_relaxed);
  return a != 0 && a == (uintptr_t)pthread_self();
}

// Walk the frame-pointer chain (kept by clang on arm64 and x86_64 macOS) without allocating.
__attribute__((noinline)) static void recordFirst(void) {
  int expected = 0;
  if (!atomic_compare_exchange_strong(&g_haveFirst, &expected, 1)) return;
  void** fp = (void**)__builtin_frame_address(0);
  int n = 0, skip = 1;
  while (fp && n < kMaxFrames && ((uintptr_t)fp & (sizeof(void*) - 1)) == 0) {
    void* pc = fp[1];
    if (!pc) break;
    if (skip) { skip = 0; } else { g_first[n++] = pc; }  // the first return address is inside the wrapper
    void** next = (void**)fp[0];
    if (next <= fp) break;  // the stack grows down: a caller's frame is higher
    fp = next;
  }
  atomic_store(&g_firstCount, n);
}

#define COUNT(counter)                       \
  do {                                       \
    if (armedHere()) {                       \
      atomic_fetch_add(&(counter), 1);       \
      recordFirst();                         \
    }                                        \
  } while (0)

// ---- allocation ----
static void* r_malloc(size_t n) { COUNT(g_malloc); return malloc(n); }
static void* r_calloc(size_t c, size_t n) { COUNT(g_malloc); return calloc(c, n); }
static void* r_realloc(void* p, size_t n) { COUNT(g_malloc); return realloc(p, n); }
static void* r_valloc(size_t n) { COUNT(g_malloc); return valloc(n); }
static void r_free(void* p) { if (p) COUNT(g_free); free(p); }
static int r_posix_memalign(void** o, size_t a, size_t n) { COUNT(g_malloc); return posix_memalign(o, a, n); }
static void* r_aligned_alloc(size_t a, size_t n) { COUNT(g_malloc); return aligned_alloc(a, n); }
static void* r_zone_malloc(malloc_zone_t* z, size_t n) { COUNT(g_malloc); return malloc_zone_malloc(z, n); }
static void* r_zone_calloc(malloc_zone_t* z, size_t c, size_t n) { COUNT(g_malloc); return malloc_zone_calloc(z, c, n); }
static void* r_zone_realloc(malloc_zone_t* z, void* p, size_t n) { COUNT(g_malloc); return malloc_zone_realloc(z, p, n); }
static void r_zone_free(malloc_zone_t* z, void* p) { if (p) COUNT(g_free); malloc_zone_free(z, p); }

DYLD_INTERPOSE(r_malloc, malloc)
DYLD_INTERPOSE(r_calloc, calloc)
DYLD_INTERPOSE(r_realloc, realloc)
DYLD_INTERPOSE(r_valloc, valloc)
DYLD_INTERPOSE(r_free, free)
DYLD_INTERPOSE(r_posix_memalign, posix_memalign)
DYLD_INTERPOSE(r_aligned_alloc, aligned_alloc)
DYLD_INTERPOSE(r_zone_malloc, malloc_zone_malloc)
DYLD_INTERPOSE(r_zone_calloc, malloc_zone_calloc)
DYLD_INTERPOSE(r_zone_realloc, malloc_zone_realloc)
DYLD_INTERPOSE(r_zone_free, malloc_zone_free)

// ---- locks ----
static int r_mutex_lock(pthread_mutex_t* m) { COUNT(g_lock); return pthread_mutex_lock(m); }
static int r_mutex_trylock(pthread_mutex_t* m) { COUNT(g_lock); return pthread_mutex_trylock(m); }
static int r_rd_lock(pthread_rwlock_t* l) { COUNT(g_lock); return pthread_rwlock_rdlock(l); }
static int r_wr_lock(pthread_rwlock_t* l) { COUNT(g_lock); return pthread_rwlock_wrlock(l); }
static int r_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) { COUNT(g_lock); return pthread_cond_wait(c, m); }
static void r_unfair_lock(os_unfair_lock_t l) { COUNT(g_lock); os_unfair_lock_lock(l); }
static long r_sem_wait(dispatch_semaphore_t s, dispatch_time_t t) { COUNT(g_lock); return dispatch_semaphore_wait(s, t); }

DYLD_INTERPOSE(r_mutex_lock, pthread_mutex_lock)
DYLD_INTERPOSE(r_mutex_trylock, pthread_mutex_trylock)
DYLD_INTERPOSE(r_rd_lock, pthread_rwlock_rdlock)
DYLD_INTERPOSE(r_wr_lock, pthread_rwlock_wrlock)
DYLD_INTERPOSE(r_cond_wait, pthread_cond_wait)
DYLD_INTERPOSE(r_unfair_lock, os_unfair_lock_lock)
DYLD_INTERPOSE(r_sem_wait, dispatch_semaphore_wait)

// ---- files ----
static int r_open(const char* p, int flags, ...) {
  COUNT(g_file);
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
  return open(p, flags, mode);
}
static int r_openat(int fd, const char* p, int flags, ...) {
  COUNT(g_file);
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
  return openat(fd, p, flags, mode);
}
static FILE* r_fopen(const char* p, const char* m) { COUNT(g_file); return fopen(p, m); }
static ssize_t r_read(int fd, void* b, size_t n) { COUNT(g_file); return read(fd, b, n); }
static ssize_t r_write(int fd, const void* b, size_t n) { COUNT(g_file); return write(fd, b, n); }
static ssize_t r_pread(int fd, void* b, size_t n, off_t o) { COUNT(g_file); return pread(fd, b, n, o); }
static ssize_t r_pwrite(int fd, const void* b, size_t n, off_t o) { COUNT(g_file); return pwrite(fd, b, n, o); }
static int r_close(int fd) { COUNT(g_file); return close(fd); }
static int r_stat(const char* p, struct stat* s) { COUNT(g_file); return stat(p, s); }
static int r_lstat(const char* p, struct stat* s) { COUNT(g_file); return lstat(p, s); }
static int r_fstat(int fd, struct stat* s) { COUNT(g_file); return fstat(fd, s); }

DYLD_INTERPOSE(r_open, open)
DYLD_INTERPOSE(r_openat, openat)
DYLD_INTERPOSE(r_fopen, fopen)
DYLD_INTERPOSE(r_read, read)
DYLD_INTERPOSE(r_write, write)
DYLD_INTERPOSE(r_pread, pread)
DYLD_INTERPOSE(r_pwrite, pwrite)
DYLD_INTERPOSE(r_close, close)
DYLD_INTERPOSE(r_stat, stat)
DYLD_INTERPOSE(r_lstat, lstat)
DYLD_INTERPOSE(r_fstat, fstat)
