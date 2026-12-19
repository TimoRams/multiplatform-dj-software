#pragma once

#include "library/RekordboxXml.h"
#include <functional>

namespace brockdj::library {

// Caller verifies mount identity and write access before and after staging.
QString stageAndPublishUsb(const QString& root, const RekordboxXmlLibrary& selection,
                           bool engine, bool update, const std::function<QString(const QString&)>& checkMount);

}
