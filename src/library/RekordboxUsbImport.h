#pragma once

#include "RekordboxXml.h"

#include <memory>

class QTemporaryDir;

namespace brockdj::library {

struct ParsedRbUsb {
    QString error;
    QString indexWarning;
    QString writeRestriction;
    RekordboxXmlLibrary library;
    std::shared_ptr<QTemporaryDir> audioDirectory;
    int skipped = 0;
    int withoutAnalysis = 0;
};

ParsedRbUsb stageRbUsbImport(const QString& mountPath, const QString& destination);

} // namespace brockdj::library
