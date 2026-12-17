// Per-thread wait objects that outlive their thread.
#pragma once
#include <mutex>
#include <vector>

namespace azimuth::win32 {
// The calling thread's T, taken from a free list (or made) on first use and
// given back to it when the thread ends. Never freed: a waker may still hold a
// pointer to it after letting go of the lock it found it under, and a stray
// notify to the next owner is only a spurious wake, which every wait rechecks.
// On the console each condition is a kernel object from a small pool, so
// threads that come and go (one per pool callback) reuse them rather than
// leaking a set each (title 1.63: up to five conditions per thread).
template<class T> T& perThread() {
    struct Pool {std::mutex lock;std::vector<T*> free;};
    static Pool* pool=new Pool;   // never destroyed: threads may end after static destruction
    struct Slot {
        T* object;
        Slot() {
            std::lock_guard<std::mutex> guard(pool->lock);
            if(pool->free.empty())object=new T;else{object=pool->free.back();pool->free.pop_back();}
        }
        ~Slot(){std::lock_guard<std::mutex> guard(pool->lock);pool->free.push_back(object);}
    };
    thread_local Slot slot;
    return *slot.object;
}
}
