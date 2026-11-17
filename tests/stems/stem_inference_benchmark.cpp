#include "stems/StemInference.h"

#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

// Explicit opt-in benchmark: uses a supplied local model, never downloads one.
int main(int argc, char** argv)
{
    using namespace brockdj::stems;
    try {
        std::string modelPath, outputPath;
        StemInferenceOptions options;
        int threads = 4, runs = 3;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                std::cout << "--model <file> [--threads N] [--runs N] [--gpu-library <file>] "
                             "[--gpu-config <JSON>] [--save-output <float32-file>]\n";
                return 0;
            }
            if (i + 1 >= argc)
                throw std::invalid_argument("missing value for " + arg);
            const std::string value = argv[++i];
            if (arg == "--model") modelPath = value;
            else if (arg == "--threads") threads = std::stoi(value);
            else if (arg == "--runs") runs = std::stoi(value);
            else if (arg == "--gpu-library") { options.preferGpu = true; options.openVinoLibraryPath = value; }
            else if (arg == "--gpu-config") options.openVinoLoadConfig = value;
            else if (arg == "--save-output") outputPath = value;
            else throw std::invalid_argument("unknown option " + arg);
        }
        if (modelPath.empty() || threads < 1 || threads > 256 || runs < 1 || runs > 100)
            throw std::invalid_argument("supply --model, threads 1..256, runs 1..100");
        using Clock = std::chrono::steady_clock;
        const auto elapsed = [](auto start) { return std::chrono::duration<double>(Clock::now() - start).count(); };
        std::string error;
        const auto start = Clock::now();
        auto inference = createOnnxStemInference(modelPath, threads, error, options);
        if (!inference) throw std::runtime_error(error);
        std::cout << "load_s=" << elapsed(start) << " backend=" << inference->backend()
                  << " warning=" << inference->acceleratorWarning() << std::endl;
        std::vector<float> left(StemInference::kWindow), right(left.size()), output(8 * left.size());
        for (std::size_t i = 0; i < left.size(); ++i) {
            const double t = static_cast<double>(i) / StemInference::kSampleRate;
            left[i] = static_cast<float>(0.3 * std::sin(2 * 3.141592653589793 * 55 * t)
                + 0.15 * std::sin(2 * 3.141592653589793 * 440 * t));
            right[i] = static_cast<float>(0.3 * std::sin(2 * 3.141592653589793 * 55 * t + 0.1)
                + 0.15 * std::sin(2 * 3.141592653589793 * 880 * t));
        }
        for (int run = 0; run < runs; ++run) {
            const auto runStart = Clock::now();
            if (!inference->separate(left.data(), right.data(), output.data(), error))
                throw std::runtime_error(error);
            const double seconds = elapsed(runStart);
            std::cout << "run=" << run << " seconds=" << seconds
                      << " audio_seconds=" << StemInference::kWindow / StemInference::kSampleRate
                      << " backend=" << inference->backend();
#if defined(__linux__) || defined(__APPLE__)
            rusage usage {};
            if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
                constexpr double divisor = 1024.0 * 1024.0;
#else
                constexpr double divisor = 1024.0;
#endif
                std::cout << " peak_rss_mib=" << usage.ru_maxrss / divisor;
            }
#endif
            std::cout << std::endl;
        }
        if (!outputPath.empty()) {
            std::ofstream file(outputPath, std::ios::binary);
            file.write(reinterpret_cast<const char*>(output.data()),
                       static_cast<std::streamsize>(output.size() * sizeof(float)));
            if (!file) throw std::runtime_error("cannot save benchmark output");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
