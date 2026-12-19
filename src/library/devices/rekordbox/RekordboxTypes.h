#pragma once

#include <QHash>
#include <QSet>
#include <QByteArray>
#include <QString>
#include <QVector>

namespace rekordbox {

enum class DeviceLibraryKind {
    GenericUsb = 0,
    LegacyPdb,
    DeviceLibraryPlus,
    LocalRb,
    EngineDj
};

struct Beat {
    double positionSec = 0.0;
    double bpm = 0.0;
    int beatInBar = 1;
};

enum class CueKind {
    MemoryCue = 0,
    HotCue,
    Loop
};

struct Cue {
    CueKind kind = CueKind::MemoryCue;
    int hotCueIndex = -1;
    double positionSec = 0.0;
    double loopEndSec = -1.0;
    QString label;
    QString color;
};

struct Phrase {
    int startBeat = 0;
    int endBeat = 0;
    QString label;
    QString color;
};

struct WaveformDetail {
    // Ordering expresses the preferred representation when sidecars coexist.
    enum class Format { None, Monochrome, Rgb, ThreeBand };
    static constexpr int columnsPerSecond = 150;
    static constexpr int maxColumns = 2'000'000;

    Format format = Format::None;
    QByteArray columns;

    [[nodiscard]] int bytesPerColumn() const noexcept {
        switch (format) {
        case Format::Monochrome: return 1;
        case Format::Rgb: return 2;
        case Format::ThreeBand: return 3;
        case Format::None: return 0;
        }
        return 0;
    }
};

struct Analysis {
    QVector<Beat> beats;
    QVector<Cue> hotCues;
    QVector<Cue> memoryCues;
    QVector<Cue> loops;
    // PWAV overview columns (0..31), not PCM or a scrolling waveform.
    QByteArray waveformPreview;
    WaveformDetail waveformDetail;
    QVector<Phrase> phrases;
};

struct Track {
    bool operator==(const Track&) const = default;
    quint32 id = 0;
    QString sourceAwareId;
    QString title;
    QString artist;
    QString album;
    QString genre;
    QString key;
    QString comment;
    QString albumArtist;
    QString label;
    qint64 dateAdded = 0;
    QString fileFormat;
    int trackNumber = 0;
    int releaseYear = 0;
    int playCount = 0;
    int sampleRate = 0;
    double bpm = 0.0;
    double durationSec = 0.0;
    int bitrateKbps = 0;
    int rating = 0;
    QString color;
    QString relativeAudioPath;
    QString relativeAnalysisPath;
    QString relativeArtworkPath;
    qint64 exportedAudioSize = 0;
    QString audioPath;
    QString audioPathError;
    bool audioPathRecovered = false;
    QString analysisPath;
    QString artworkPath;
    // Validated absolute offset in a legacy export.pdb; zero for modern rows.
    quint64 legacyBpmOffset = 0;
};

struct Playlist {
    bool operator==(const Playlist&) const = default;
    quint64 id = 0;
    quint64 parentId = 0;
    quint32 sortOrder = 0;
    bool folder = false;
    QString name;
    QVector<quint32> trackIds;
    QString localMembershipId;
    qsizetype localTrackCount = 0;
    bool localHistorySession = false;
};

struct DeviceIndex {
    QString deviceId;
    QString mountPath;
    DeviceLibraryKind kind = DeviceLibraryKind::GenericUsb;
    QString warning;
    // Reading remains possible when a database carries authoritative cues or
    // coexisting exports disagree about the analysis files.
    QString metadataWriteRestriction;
    QVector<Track> tracks;
    QVector<Playlist> playlists;
    QHash<quint32, qsizetype> trackById;
    QHash<QString, qsizetype> trackBySourceAwareId;
    QSet<QString> conflictingFatAudioPaths;
};

// Background colour a device was assigned in the exporting library software.
// The numbering matches the track-colour palette; 0 means the user left the
// device on the neutral default.
enum class DeviceColor {
    None = 0,
    Pink,
    Red,
    Orange,
    Yellow,
    Green,
    Aqua,
    Blue,
    Purple,
    // A value a newer exporter wrote that this build does not know yet. Kept
    // distinct from None so the UI can stay neutral without pretending the
    // device had no colour at all.
    Unknown
};

// How a device presents itself, independent of which track library it carries.
// A device that was never named in the exporting software leaves `name` empty
// and the caller falls back to the filesystem volume label.
struct DeviceIdentity {
    QString name;
    DeviceColor color = DeviceColor::None;
    // The value exactly as stored, so nothing is lost when a future exporter
    // introduces a colour this build cannot name.
    int rawColorType = 0;
};

struct ReadResult {
    bool ok = false;
    QString error;
};

} // namespace rekordbox
