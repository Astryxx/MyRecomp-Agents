#pragma once
// Android: threads with a big stack. Android gives a new thread about 1 MiB of stack. That is too
// little for vkd3d's HLSL compiler, which is recursive, and for the GX thread, which can compile
// shaders too. These threads get 8 MiB, as a Linux thread has. The memory is reserved: the system
// gives memory only to the pages in use. Windows and Linux keep their std::threads.
#ifdef __ANDROID__
#include "../log.h"

#include <pthread.h>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

constexpr size_t kGxBigStackSize = (size_t)8 << 20;

// Starts fn on a new detached thread with an 8 MiB stack.
inline void Gx_StartBigStackThread(void (*fn)(), const char* what)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kGxBigStackSize);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    const int err = pthread_create(
        &thread, &attr,
        [](void* p) -> void* {
            reinterpret_cast<void (*)()>(p)();
            return nullptr;
        },
        reinterpret_cast<void*>(fn));
    pthread_attr_destroy(&attr);
    if (err != 0)
    {
        // a thread with the default stack is better than no thread
        LOG_WARN("{}: no thread with an 8 MiB stack ({}); using the default stack", what, strerror(err));
        std::thread(fn).detach();
    }
}

// A joinable thread with an 8 MiB stack, for work that the caller waits for (the installation
// from the disc image, the check of the game files). It works as a std::thread: call join()
// before it goes away or gets a new thread, or the program stops (std::terminate).
class Gx_BigStackThread
{
public:
    Gx_BigStackThread() = default;
    Gx_BigStackThread(std::function<void()> fn, const char* what)
    {
        auto* job = new std::function<void()>(std::move(fn));
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, kGxBigStackSize);
        const int err = pthread_create(&m_thread, &attr, Run, job);
        pthread_attr_destroy(&attr);
        if (err == 0)
        {
            m_started = true;
            return;
        }
        // a thread with the default stack is better than no thread
        LOG_WARN("{}: no thread with an 8 MiB stack ({}); using the default stack", what, strerror(err));
        m_fallback = std::thread(Run, job);
    }
    Gx_BigStackThread(Gx_BigStackThread&& other) noexcept { *this = std::move(other); }
    Gx_BigStackThread& operator=(Gx_BigStackThread&& other) noexcept
    {
        if (joinable()) std::terminate();
        m_thread = other.m_thread;
        m_started = std::exchange(other.m_started, false);
        m_fallback = std::move(other.m_fallback);
        return *this;
    }
    Gx_BigStackThread(const Gx_BigStackThread&) = delete;
    Gx_BigStackThread& operator=(const Gx_BigStackThread&) = delete;
    ~Gx_BigStackThread()
    {
        if (joinable()) std::terminate();
    }

    bool joinable() const { return m_started || m_fallback.joinable(); }
    void join()
    {
        if (m_started)
        {
            pthread_join(m_thread, nullptr);
            m_started = false;
        }
        else if (m_fallback.joinable())
            m_fallback.join();
    }

private:
    // The thread owns the job and deletes it at the end.
    static void* Run(void* p)
    {
        std::unique_ptr<std::function<void()>> job(static_cast<std::function<void()>*>(p));
        (*job)();
        return nullptr;
    }

    pthread_t m_thread{};
    bool m_started = false;   // m_thread runs and is not joined yet
    std::thread m_fallback;   // the thread when pthread_create refused the big stack
};
#endif
