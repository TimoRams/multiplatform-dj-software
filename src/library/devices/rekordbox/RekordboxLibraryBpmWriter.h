#pragma once
#include "library/devices/rekordbox/RekordboxTypes.h"

namespace rekordbox {
// Prepared replacements join the same durable transaction as the ANLZ files.
struct MetadataReplacement { QString path; QByteArray before, after; };
class LibraryBpmWriter final
{
public:
    struct Result : ReadResult { QVector<MetadataReplacement> files; };
    [[nodiscard]] Result prepare(const QString& root, const Track& track, int bpm100) const;
};
}
