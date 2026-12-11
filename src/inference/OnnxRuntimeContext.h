#pragma once

#include "inference/BackgroundPriority.h"

#include <onnxruntime_cxx_api.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <cstdio>
#include <new>
#include <system_error>
#include <thread>

namespace brockdj::inference {

inline OrtCustomThreadHandle createLowPriorityThread(void*, OrtThreadWorkerFn fn, void* param)
{
    try {
        auto* thread = new std::thread([fn, param] {
            lowerCurrentThreadPriority();
            fn(param);
        });
        return reinterpret_cast<OrtCustomThreadHandle>(thread);
    } catch (const std::bad_alloc&) {
        std::fputs("[inference] Cannot allocate an inference thread\n", stderr);
    } catch (const std::system_error& error) {
        std::fprintf(stderr, "[inference] Cannot start an inference thread: %s\n", error.what());
    }
    return nullptr;
}

inline void joinLowPriorityThread(OrtCustomThreadHandle handle)
{
    auto* thread = reinterpret_cast<std::thread*>(const_cast<OrtCustomHandleType*>(handle));
    if (thread->joinable())
        thread->join();
    delete thread;
}

inline void configureAnalysisThreads(Ort::SessionOptions& options)
{
    // Only one model runs at a time. Leave the other cores to audio, the UI and decoding.
    const int threads = std::thread::hardware_concurrency() >= 6 ? 2 : 1;
    options.SetIntraOpNumThreads(threads);
    options.SetInterOpNumThreads(1);
    options.AddConfigEntry("session.intra_op.allow_spinning", "0");
    options.SetCustomCreateThreadFn(createLowPriorityThread);
    options.SetCustomJoinThreadFn(joinLowPriorityThread);
}

inline Ort::Env& environment()
{
    static Ort::Env env = [] {
#if defined(_WIN32)
        const int error = _putenv_s("ORT_DISABLE_TELEMETRY", "1");
#else
        const int error = setenv("ORT_DISABLE_TELEMETRY", "1", 1);
#endif
        if (error != 0)
            throw std::runtime_error("Cannot disable ONNX Runtime telemetry");
        Ort::Env value(ORT_LOGGING_LEVEL_ERROR, "BrockDJ");
        value.DisableTelemetryEvents();
        return value;
    }();
    return env;
}

// Worker-only admission. Give queued stem work priority between beat windows.
class InferenceSlot {
public:
    template<class Cancelled>
    explicit InferenceSlot(bool stem, Cancelled cancelled)
    {
        std::unique_lock lock(s_mutex);
        if (stem) ++s_stemWaiters;
        while ((s_busy || (!stem && s_stemWaiters != 0)) && !cancelled())
            s_available.wait_for(lock, std::chrono::milliseconds(15));
        if (stem) --s_stemWaiters;
        if (!cancelled()) {
            s_busy = true;
            m_acquired = true;
        } else {
            s_available.notify_all();
        }
    }

    ~InferenceSlot()
    {
        if (m_acquired) {
            std::lock_guard lock(s_mutex);
            s_busy = false;
            s_available.notify_all();
        }
    }

    InferenceSlot(const InferenceSlot&) = delete;
    InferenceSlot& operator=(const InferenceSlot&) = delete;
    explicit operator bool() const noexcept { return m_acquired; }

private:
    inline static std::mutex s_mutex;
    inline static std::condition_variable s_available;
    inline static unsigned s_stemWaiters = 0;
    inline static bool s_busy = false;
    bool m_acquired = false;
};

} // namespace brockdj::inference
