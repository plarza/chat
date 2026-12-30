#pragma once
// One thread: nobody to wait for.
typedef int os_unfair_lock;
#define OS_UNFAIR_LOCK_INIT 0
#define os_unfair_lock_lock(l) ((void)(l))
#define os_unfair_lock_unlock(l) ((void)(l))
#define os_unfair_lock_trylock(l) ((void)(l), 1)
