#include "app/ApplicationBootstrap.h"
#if BROCKDJ_HAS_BEAT_THIS
#include "analysis/neural/BeatThis.h"
#endif

#if BROCKDJ_HAS_LINKSEG
#include "analysis/neural/LinkSeg.h"
#endif

#include <cstring>
#include <iostream>

int main(int argc, char* argv[])
{
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--version") == 0) {
            std::cout << "BrockDJ " << BROCKDJ_VERSION
                      << " (" << BROCKDJ_BUILD_ARCH << ")\n";
            return 0;
        }
        if (std::strcmp(argv[index], "--beat-this-smoke") == 0
            || std::strcmp(argv[index], "--beat-this-benchmark") == 0
            || std::strcmp(argv[index], "--structure-analysis") == 0) {
#if BROCKDJ_HAS_BEAT_THIS
            return analysis::beat_this::runTool(argc, argv);
#else
            return 1;
#endif
        }
        if (std::strcmp(argv[index], "--linkseg-smoke") == 0) {
#if BROCKDJ_HAS_LINKSEG
            return analysis::linkseg::smokeTest(argc, argv);
#else
            return 1;
#endif
        }
        if (std::strcmp(argv[index], "--ci-smoke-test") == 0)
            return runCiSmokeTest(argc, argv, true);
        if (std::strcmp(argv[index], "--ci-runtime-smoke-test") == 0)
            return runCiSmokeTest(argc, argv, false);
        if (std::strcmp(argv[index], "--ci-startup-smoke-test") == 0)
            return runApplication(argc, argv);
        if (std::strcmp(argv[index], "--ci-startup-early-close-test") == 0)
            return runApplication(argc, argv);
    }

    return runApplication(argc, argv);
}
