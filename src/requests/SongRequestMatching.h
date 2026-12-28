#pragma once

#include "SongMatcher.h"
#include "SongRequestStore.h"

// What happens to a wish once it is in the list: it is looked up in the library and gets a status.
// Kept apart from the controller so it can be tested without a database.
namespace SongRequestMatching {

// trackId is set when the wish came with a library track already (library mode).
inline void matchWish(SongRequestStore& store, const SongIndex& index, int id, const QString& text, const QString& trackId)
{
    if (index.size() == 0)
        return;
    if (!trackId.isEmpty()) {
        const int track = index.indexOfId(trackId);
        if (track >= 0)
            store.setMatch(id, SongRequestStore::Status::Available, trackId, SongIndex::label(index.track(track)));
        return;
    }
    const auto result = index.find(text, 3);
    if (result.verdict == SongIndex::Verdict::None) {
        store.setMatch(id, SongRequestStore::Status::Missing, QString(), QString());
        return;
    }
    const LibraryTrack& best = index.track(result.matches.front().track);
    // Clearly one song: in the library. Otherwise a guess that the DJ confirms with one tap.
    store.setMatch(id,
                   result.verdict == SongIndex::Verdict::Found ? SongRequestStore::Status::Available
                                                               : SongRequestStore::Status::Pending,
                   best.id, SongIndex::label(best));
}

// After the library changed: wishes nobody decided on are looked up again.
inline void rematchOpen(SongRequestStore& store, const SongIndex& index)
{
    for (int row = 0; row < store.rowCount(); ++row) {
        const auto idx = store.index(row);
        const QString status = store.data(idx, SongRequestStore::StatusRole).toString();
        if (!store.isManualAt(row) && (status == QLatin1String("pending") || status == QLatin1String("missing")))
            matchWish(store, index, store.data(idx, SongRequestStore::IdRole).toInt(), store.textAt(row), QString());
    }
}

inline void acceptSuggestion(SongRequestStore& store, const SongIndex& index, int requestId)
{
    const int row = store.indexOfId(requestId);
    const QString trackId = store.matchedTrackIdAt(row);
    const int track = trackId.isEmpty() ? -1 : index.indexOfId(trackId);
    if (row >= 0 && track >= 0)
        store.setMatch(requestId, SongRequestStore::Status::Available, trackId, SongIndex::label(index.track(track)));
}

} // namespace SongRequestMatching
