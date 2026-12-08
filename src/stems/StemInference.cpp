#include "stems/StemInference.h"
#include "stems/Utf8Path.h"

#include <vector>

#if BROCKDJ_HAS_ONNXRUNTIME
#include "inference/OnnxRuntimeContext.h"
#include <onnxruntime_cxx_api.h>

#include <array>
#include <initializer_list>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_map>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif
#endif

namespace brockdj::stems {

#if BROCKDJ_HAS_ONNXRUNTIME
namespace {

// Lower background priority to reduce contention with the audio callback and UI.
void lowerCurrentThreadPriority() noexcept
{
#if defined(__linux__)
    (void) setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#elif defined(_WIN32)
    (void) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
    (void) pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
}

OrtCustomThreadHandle createLowPriorityThread(void*, OrtThreadWorkerFn fn, void* param)
{
    try {
        auto* thread = new std::thread([fn, param] {
            lowerCurrentThreadPriority();
            fn(param);
        });
        return reinterpret_cast<OrtCustomThreadHandle>(thread);
    } catch (const std::bad_alloc&) {
        std::fputs("[stems] Cannot allocate an inference thread\n", stderr);
    } catch (const std::system_error& error) {
        std::fprintf(stderr, "[stems] Cannot start an inference thread: %s\n", error.what());
    }
    return nullptr;
}

void joinLowPriorityThread(OrtCustomThreadHandle handle)
{
    auto* thread = reinterpret_cast<std::thread*>(const_cast<OrtCustomHandleType*>(handle));
    if (thread->joinable())
        thread->join();
    delete thread;
}

class OnnxStemInference final : public StemInference
{
public:
    OnnxStemInference(std::vector<std::string> modelPaths, int threads, const StemInferenceOptions& config)
        : m_env(brockdj::inference::environment())
        , m_modelPaths(std::move(modelPaths))
        , m_threads(threads)
        , m_specialistOutput(m_modelPaths.size() > 1 ? kModelStems * 2 * kWindow : 0)
    {
        auto options = cpuOptions();
        if (config.preferGpu) {
            try {
                configureGpu(options, config);
            } catch (const Ort::Exception& error) {
                warn(std::string("GPU initialization failed: ") + error.what());
                m_backend = "CPU";
                options = cpuOptions();
            }
        }
        try {
            loadSessions(options);
        } catch (const Ort::Exception& error) {
            if (m_backend == "CPU")
                throw;
            fallBackToCpu(std::string("GPU model initialization failed: ") + error.what());
        }
    }

    std::string backend() const override { return m_backend; }
    std::string acceleratorWarning() const override { return m_warning; }

private:
    Ort::SessionOptions cpuOptions() const
    {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(m_threads);
        options.SetInterOpNumThreads(1);
#if defined(__APPLE__) && defined(__x86_64__) && ORT_API_VERSION == 23
        // The pinned Intel macOS runtime crashes during HTDemucs session
        // initialization in CI. Use the original graph on this runtime.
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_DISABLE_ALL);
#else
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#endif
        options.DisableCpuMemArena();
        options.DisableMemPattern();
        // The model has very large foldable constants. Bound the optimizer's
        // temporary allocations; older runtimes can only disable folding.
#if ORT_API_VERSION >= 27
        options.AddConfigEntry("optimization.constant_folding_max_output_size_in_bytes", "1048576");
#else
        options.AddConfigEntry("optimization.disable_specified_optimizers", "ConstantFolding");
#endif
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        options.SetCustomCreateThreadFn(createLowPriorityThread);
        options.SetCustomJoinThreadFn(joinLowPriorityThread);
        return options;
    }

    struct ModelSession {
        Ort::Session session;
        std::string inputName;
        std::string outputName;
    };

    ModelSession createSession(const std::string& modelPath, const Ort::SessionOptions& options)
    {
        const auto nativePath = pathFromUtf8(modelPath);
        Ort::Session session(m_env, nativePath.c_str(), options);
        if (session.GetInputCount() != 1 || session.GetOutputCount() != 1)
            throw Ort::Exception("Expected one waveform input and one four-stem output", ORT_INVALID_GRAPH);
        const auto validate = [](const Ort::TypeInfo& type, std::initializer_list<std::int64_t> expected) {
            const auto tensor = type.GetTensorTypeAndShapeInfo();
            const auto shape = tensor.GetShape();
            if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != expected.size())
                return false;
            return std::equal(shape.begin(), shape.end(), expected.begin(),
                              [](auto size, auto wanted) { return size < 0 || size == wanted; });
        };
        if (!validate(session.GetInputTypeInfo(0), { 1, 2, kWindow })
            || !validate(session.GetOutputTypeInfo(0), { 1, kModelStems, 2, kWindow }))
            throw Ort::Exception("The stem model has an incompatible waveform shape", ORT_INVALID_GRAPH);
        Ort::AllocatorWithDefaultOptions allocator;
        const auto input = session.GetInputNameAllocated(0, allocator);
        const auto output = session.GetOutputNameAllocated(0, allocator);
        return { std::move(session), input.get(), output.get() };
    }

    void loadSessions(const Ort::SessionOptions& options)
    {
        std::vector<ModelSession> sessions;
        sessions.reserve(m_modelPaths.size());
        for (const auto& path : m_modelPaths)
            sessions.push_back(createSession(path, options));
        m_sessions = std::move(sessions);
    }

    void warn(std::string message)
    {
        m_warning = std::move(message);
        std::fprintf(stderr, "[stems] %s; using CPU\n", m_warning.c_str());
    }

#if ORT_API_VERSION >= 23 && (defined(__linux__) || defined(_WIN32))
    // NVIDIA GPUs through the bundled CUDA provider; needs the CUDA 13 runtime and cuDNN 9.
    bool tryCuda(Ort::SessionOptions& options)
    {
        const auto providers = Ort::GetAvailableProviders();
        if (std::find(providers.begin(), providers.end(), "CUDAExecutionProvider") == providers.end())
            return false;
        try {
            Ort::CUDAProviderOptions cuda;
            cuda.Update({
                {"device_id", "0"},
                {"arena_extend_strategy", "kSameAsRequested"},
                {"cudnn_conv_algo_search", "HEURISTIC"},
            });
            options.AppendExecutionProvider_CUDA_V2(*cuda);
        } catch (const Ort::Exception& error) {
            std::fprintf(stderr, "[stems] CUDA provider unavailable: %s\n", error.what());
            return false;
        }
        m_backend = "CUDA NVIDIA GPU";
        return true;
    }
#endif

    void configureGpu(Ort::SessionOptions& options, const StemInferenceOptions& config)
    {
#if defined(__APPLE__)
        (void) config;
        const auto providers = Ort::GetAvailableProviders();
        if (std::find(providers.begin(), providers.end(), "CoreMLExecutionProvider") == providers.end()) {
            warn("CoreML is unavailable in this ONNX Runtime");
            return;
        }
        options.AppendExecutionProvider("CoreML", {
            {"ModelFormat", "MLProgram"}, {"MLComputeUnits", "CPUAndGPU"},
            {"RequireStaticInputShapes", "1"}
        });
        m_backend = "CoreML CPU/GPU";
#elif ORT_API_VERSION >= 23 && (defined(__linux__) || defined(_WIN32))
        if (tryCuda(options)) {
            return;
        }
        if (config.openVinoLibraryPath.empty()) {
            warn("No NVIDIA CUDA runtime and no OpenVINO GPU plugin found (see stems setup instructions)");
            return;
        }
        const auto nativePath = pathFromUtf8(config.openVinoLibraryPath);
        m_env.RegisterExecutionProviderLibrary("OpenVINOExecutionProvider", nativePath.c_str());
        for (const auto& device : m_env.GetEpDevices()) {
            if (std::string_view(device.EpName()) != "OpenVINOExecutionProvider"
                || device.Device().Type() != OrtHardwareDeviceType_GPU)
                continue;
            options.AppendExecutionProvider_V2(m_env, { device },
                std::unordered_map<std::string, std::string> {
                    {"load_config", config.openVinoLoadConfig.empty()
                        ? kDefaultOpenVinoLoadConfig : config.openVinoLoadConfig}
                });
            m_backend = "OpenVINO Intel GPU";
            return;
        }
        warn("No Intel GPU compute device found; install the Intel OpenCL compute driver");
#else
        (void) options;
        (void) config;
        warn("GPU stems are unavailable on this platform or ONNX Runtime version");
#endif
    }

    void fallBackToCpu(std::string message)
    {
        warn(std::move(message));
        m_backend = "CPU";
        m_sessions.clear();
        loadSessions(cpuOptions());
    }

public:
    bool separate(const float* left, const float* right, float* output, std::string& error) override
    {
        if (m_sessions.empty()) {
            error = "Stem model sessions are unavailable";
            return false;
        }
        bool cancelled = false;
        try {
            brockdj::inference::InferenceSlot slot(true, [this] {
                std::lock_guard lock(m_runMutex);
                return m_abortRequested;
            });
            if (!slot) {
                std::lock_guard lock(m_runMutex);
                m_abortRequested = false;
                error = "aborted";
                return false;
            }
            std::copy_n(left, kWindow, m_input.begin());
            std::copy_n(right, kWindow, m_input.begin() + kWindow);
            const std::array<std::int64_t, 3> inputShape { 1, 2, kWindow };
            const std::array<std::int64_t, 4> outputShape { 1, kModelStems, 2, kWindow };
            auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            Ort::Value input = Ort::Value::CreateTensor<float>(
                memory, m_input.data(), m_input.size(), inputShape.data(), inputShape.size());
            const bool specialists = m_sessions.size() > 1;
            auto* modelOutput = specialists ? m_specialistOutput.data() : output;
            Ort::Value out = Ort::Value::CreateTensor<float>(
                memory, modelOutput, static_cast<std::size_t>(kModelStems * 2 * kWindow),
                outputShape.data(), outputShape.size());
            Ort::RunOptions runOptions;
            {
                std::lock_guard lock(m_runMutex);
                if (m_abortRequested) {
                    m_abortRequested = false;
                    error = "aborted";
                    return false;
                }
                m_activeRun = &runOptions;
            }
            struct ClearActive {
                OnnxStemInference& self;
                bool& cancelled;
                ~ClearActive()
                {
                    std::lock_guard lock(self.m_runMutex);
                    cancelled = self.m_abortRequested;
                    self.m_activeRun = nullptr;
                    self.m_abortRequested = false;
                }
            } clearActive { *this, cancelled };
            for (std::size_t index = 0; index < m_sessions.size(); ++index) {
                auto& model = m_sessions[index];
                const char* inputNames[] { model.inputName.c_str() };
                const char* outputNames[] { model.outputName.c_str() };
                model.session.Run(runOptions, inputNames, &input, 1, outputNames, &out, 1);
                if (specialists) {
                    const auto offset = index * 2 * kWindow;
                    std::copy_n(modelOutput + offset, 2 * kWindow, output + offset);
                }
            }
            if (!std::all_of(output, output + kModelStems * 2 * kWindow,
                             [](float value) { return std::isfinite(value); }))
                throw Ort::Exception("Stem model returned non-finite audio samples", ORT_FAIL);
            return true;
        } catch (const Ort::Exception& exception) {
            if (!cancelled && m_backend != "CPU") {
                try {
                    fallBackToCpu(std::string("GPU inference failed: ") + exception.what());
                    return separate(left, right, output, error);
                } catch (const Ort::Exception& cpuError) {
                    error = cpuError.what();
                    return false;
                }
            }
            error = exception.what();
            return false;
        }
    }

    void abort() noexcept override
    {
        std::lock_guard lock(m_runMutex);
        m_abortRequested = true;
        if (m_activeRun) {
            try {
                m_activeRun->SetTerminate();
            } catch (const Ort::Exception& error) {
                std::fprintf(stderr, "[stems] Cannot abort inference: %s\n", error.what());
            }
        }
    }

private:
    Ort::Env& m_env;
    std::vector<std::string> m_modelPaths;
    int m_threads;
    std::string m_backend = "CPU";
    std::string m_warning;
    std::vector<ModelSession> m_sessions;
    std::vector<float> m_input = std::vector<float>(static_cast<std::size_t>(2 * kWindow));
    std::vector<float> m_specialistOutput;
    std::mutex m_runMutex;
    Ort::RunOptions* m_activeRun = nullptr;
    bool m_abortRequested = false;
};

} // namespace
#endif

bool onnxStemInferenceAvailable() noexcept
{
    return BROCKDJ_HAS_ONNXRUNTIME != 0;
}

static std::unique_ptr<StemInference> createInference(std::vector<std::string> modelPaths, int threads,
                                                     std::string& error, const StemInferenceOptions& options)
{
#if BROCKDJ_HAS_ONNXRUNTIME
    try {
        lowerCurrentThreadPriority();
        return std::make_unique<OnnxStemInference>(std::move(modelPaths), std::max(1, threads), options);
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
#else
    (void) modelPaths;
    (void) threads;
    (void) options;
    error = "This build has no ONNX Runtime (rebuild with BROCKDJ_ENABLE_STEMS=ON)";
    return nullptr;
#endif
}

std::unique_ptr<StemInference> createOnnxStemInference(const std::string& modelPath, int threads,
                                                       std::string& error, const StemInferenceOptions& options)
{
    return createInference({ modelPath }, threads, error, options);
}

std::unique_ptr<StemInference> createOnnxStemInference(
    const std::array<std::string, StemInference::kModelStems>& specialistPaths, int threads,
    std::string& error, const StemInferenceOptions& options)
{
    return createInference({ specialistPaths.begin(), specialistPaths.end() }, threads, error, options);
}

} // namespace brockdj::stems
