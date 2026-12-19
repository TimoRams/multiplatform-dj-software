#include "library/devices/EngineLibrary.h"
#include "library/devices/DeviceLibraryManager.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto require = [](bool ok, const char* message) {
        if (!ok)
            qCritical() << message;
        return ok;
    };
    bool ok = true;
    QTemporaryDir wave;
    if (!wave.isValid())
        return 1;
    QByteArray pcm;
    QDataStream out(&pcm, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << quint32(88200 + 36);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << quint32(44100)
        << quint32(88200) << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << quint32(88200);
    pcm.append(88200, '\0');
    for (const auto& name : {"first.wav", "second.wav"}) {
        QFile audio(wave.filePath(name));
        if (!audio.open(QIODevice::WriteOnly) || audio.write(pcm) != pcm.size())
            return 1;
    }
    QTemporaryDir engine;
    brockdj::library::RekordboxXmlLibrary library;
    brockdj::library::RekordboxXmlTrack song;
    song.title = QStringLiteral("Über den Wolken");
    song.path = wave.filePath("first.wav");
    song.bpm = 123.25;
    song.beats = {{0.0, 1, 123.25}, {60.0 / 123.25, 2, 123.25}};
    song.marks.append({QStringLiteral("Start"), 0.1, -1, 0, false, {}});
    library.tracks.append(song);
    song.path = wave.filePath(QStringLiteral("second.wav"));
    song.title = QStringLiteral("Another track");
    library.tracks.append(song);
    brockdj::library::RekordboxXmlNode list;
    list.name = QStringLiteral("Engine test");
    library.playlists.append(list);
    if (!engine.isValid())
        return 1;
    const auto error = brockdj::engineusb::writeStaged(engine.path(), library);
    ok &= require(error.isEmpty(), qPrintable(QStringLiteral("Engine export: ") + error));
    ok &= require(!brockdj::engineusb::writeStaged(engine.path(), library).isEmpty(),
                  "Engine export cannot overwrite existing music");
    DeviceLibraryManager usb(false, nullptr);
    usb.setUsbLibraryAccess(true, true);
    usb.inspectTestMounts({engine.path(), wave.path()});
    const auto wait = [](auto done) {
        QElapsedTimer timeout;
        timeout.start();
        while (!done() && timeout.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
            QThread::msleep(5);
        }
        return done();
    };
    ok &= require(wait([&] { return !usb.busy(); }), "Engine scan completes");
    QVariantMap drive;
    for (const auto& device : usb.devices())
        if (device.toMap().value("libraryType") == "engineDj")
            drive = device.toMap();
    ok &= require(drive.value("readOnly").toBool() && drive.value("trackCount").toInt() == 2,
                  "Engine DJ discovered alongside a plain USB drive");
    usb.chooseDevice(drive.value("id").toString());
    usb.choosePlaylist(usb.currentPlaylists().value(0).toMap().value("id").toString());
    ok &= require(wait([&] { return usb.trackCount() == 2; })
                  && usb.trackAt(0).value("title") == library.tracks.first().title
                  && usb.trackAt(0).value("bpm").toDouble() == 123.25, "Engine track order and metadata");
    QVariantMap loaded;
    bool finished = false;
    usb.requestDeckLoad(usb.trackAt(0).value("trackId").toString(), "A",
        [&](const QVariantMap& request, const QString&) { loaded = request; finished = true; });
    ok &= require(wait([&] { return finished; }) && loaded.value("sourceType") == "engineDj"
                  && QFileInfo(loaded.value("filePath").toString()).size() == pcm.size(),
                  "Engine deck request resolves exported music");

    return ok ? 0 : 1;
}
