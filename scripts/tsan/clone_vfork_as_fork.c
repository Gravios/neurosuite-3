/* clone_vfork_as_fork.c -- preloaded into the processes of a ThreadSanitizer test run.
 *
 * QProcess (Qt 6.4 and later, on Linux) starts its child with
 *     clone(CLONE_VM | CLONE_VFORK | CLONE_PIDFD | SIGCHLD)
 * -- vfork semantics: the child runs in the parent's memory until it execs.  TSan intercepts
 * clone() and treats it as a fork, so the child's bookkeeping lands in the parent's own state,
 * and the parent then aborts on "CHECK failed: tsan_rtl.cpp ((!thr->slot)) != (0)" -- a runtime
 * failure, not a report, that ends the process with the run's exitcode.  Klusters starts
 * KiloKlustaKwik this way, so every recluster test died with it.
 *
 * This clone() drops CLONE_VM and CLONE_VFORK and hands the call on (to TSan's interceptor):
 * an ordinary fork with a pidfd, which TSan handles.  The child is a copy rather than a sharer,
 * which QProcess does not rely on (a failed exec is still reported through its pipe).  Nothing
 * else changes.  Build it uninstrumented and put it first in LD_PRELOAD (run-ctest.sh does). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <sched.h>
#include <stdarg.h>

typedef int (*clone_fn)(int (*)(void*), void*, int, void*, ...);

int clone(int (*fn)(void*), void* stack, int flags, void* arg, ...)
{
    /* clone's optional arguments, by the flags that use them: parent_tid, tls, child_tid.  All
     * three are always passed on; the kernel reads only those its flags name. */
    va_list ap;
    va_start(ap, arg);
    void* parentTid = va_arg(ap, void*);
    void* tls = va_arg(ap, void*);
    void* childTid = va_arg(ap, void*);
    va_end(ap);
    static clone_fn next;
    if (!next) next = (clone_fn)dlsym(RTLD_NEXT, "clone");
    if ((flags & CLONE_VM) && (flags & CLONE_VFORK)) flags &= ~(CLONE_VM | CLONE_VFORK);
    return next(fn, stack, flags, arg, parentTid, tls, childTid);
}
