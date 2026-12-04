#pragma once

#include <QString>

namespace analysis {

struct AnalysisStatus {
    QString stage;
    QString beatResult;

    bool operator==(const AnalysisStatus&) const = default;
};

} // namespace analysis
