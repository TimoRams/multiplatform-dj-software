#pragma once

#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Library-only metadata edits (the audio files are never touched).
//
// Writable fields: title, artist, album, genre, comment (text), rating and
// energy (0-5) and color ("" or "#RRGGBB"). Everything else is ignored, so a
// caller cannot write an arbitrary column.
namespace brockdj::library {

// Returns only the valid, normalised fields: text is trimmed and length
// limited, an empty title is dropped (a track always keeps a name), numbers
// outside 0-5 and malformed colors are dropped.
QVariantMap sanitizeTrackFields(const QVariantMap& fields);

// Writes the sanitised fields to every id inside one transaction. Returns the
// number of tracks that exist and were updated, or -1 when nothing valid was
// given or the transaction failed (then no track changed).
int updateTrackFields(QSqlDatabase& db, const QStringList& trackIds, const QVariantMap& fields);

// Adds one tag to every track inside one transaction. Returns the number of
// tracks that now carry the tag, or -1 on error.
int addTagToTracks(QSqlDatabase& db, const QStringList& trackIds, const QString& tagId);

} // namespace brockdj::library
