#pragma once

#include "library/devices/rekordbox/RekordboxDeviceSource.h"
#include "library/RekordboxXml.h"

namespace brockdj::engineusb {

inline const QString databasePath = QStringLiteral("Engine Library/Database2/m.db");

rekordbox::DeviceSource::Result read(const QString& root, const QString& deviceId);
QString writeStaged(const QString& root, const library::RekordboxXmlLibrary& library,
                    int existingCount = -1);

}
