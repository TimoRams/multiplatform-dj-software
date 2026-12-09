#pragma once

#include <QString>

namespace brockdj::library { struct RekordboxXmlLibrary; }

namespace rekordbox {

// Populates an empty staging directory. Returns an error message on failure.
QString writeUsbLibrary(const QString& stagingPath, const brockdj::library::RekordboxXmlLibrary& library);

} // namespace rekordbox
