#include "library/devices/rekordbox/RekordboxAnalysisWriter.h"
#include "library/devices/rekordbox/RekordboxDeviceSource.h"
#include "library/devices/DeviceLibraryManager.h"
#include "library/devices/rekordbox/RekordboxGridEdit.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QElapsedTimer>
#include <algorithm>
#include <QtEndian>
#include <iostream>

#ifdef BROCKDJ_HAVE_SQLCIPHER
bool createModernBpmTestDatabase(const QString& path);
bool verifyModernBpmTestDatabase(const QString& path, int bpm100);
#endif

namespace {
bool check(bool value, const char* message)
{
    if (!value) std::cerr << "FAIL USB write: " << message << '\n';
    return value;
}
void be32(QByteArray& b, int p, quint32 n) { qToBigEndian(n, b.data() + p); }
void be16(QByteArray& b, int p, quint16 n) { qToBigEndian(n, b.data() + p); }
quint32 get32(const QByteArray& b, int p) { return qFromBigEndian<quint32>(b.constData() + p); }
QByteArray sha(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex(); }
bool save(const QString& p, const QByteArray& b)
{
    QFile f(p); return f.open(QIODevice::WriteOnly) && f.write(b) == b.size();
}
QByteArray read(const QString& p) { QFile f(p); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll(); }
QByteArray tag(const char* type, int header, QByteArray body)
{
    QByteArray result(12, '\0'); result.replace(0, 4, type);
    be32(result, 4, header); result += body; be32(result, 8, result.size()); return result;
}
QByteArray anlz(const QVector<QByteArray>& tags)
{
    QByteArray out(28, '\0'); out.replace(0,4,"PMAI"); be32(out,4,28);
    for (const auto& t : tags) out += t;
    be32(out,8,out.size()); return out;
}
QByteArray pathTag()
{
    QByteArray body(4, '\0');
    for (auto c : QStringLiteral("/Contents/test.wav") + QChar(0)) {
        body.append(char(c.unicode() >> 8)); body.append(char(c.unicode()));
    }
    be32(body,0,body.size()-4); return tag("PPTH",16,body);
}
QByteArray basicCue()
{
    QByteArray entry(56, '\0'); entry.replace(0,4,"PCPT");
    be32(entry,4,28); be32(entry,8,56); be32(entry,12,1);
    be32(entry,20,0x10000); entry[28]=1; be16(entry,30,1000);
    be32(entry,32,10000); be32(entry,36,0xffffffff);
    QByteArray body(12, '\0'); be32(body,0,1); be16(body,6,1); be32(body,8,0xffffffff);
    return tag("PCOB",24,body+entry);
}
QByteArray extendedCue()
{
    QByteArray entry(50, '\0'); entry.replace(0,4,"PCP2");
    be32(entry,4,16); be32(entry,8,entry.size()+6); be32(entry,12,1);
    entry[16]=1; be16(entry,18,1000); be32(entry,20,10000);
    be32(entry,24,0xffffffff); be32(entry,40,2);
    entry += "opaque";
    QByteArray body(8, '\0'); be32(body,0,1); be16(body,4,1);
    return tag("PCO2",20,body+entry);
}
QByteArray grid(bool dynamic = false)
{
    QByteArray body(12+8*8, '\0'); be32(body,4,0x80000); be32(body,8,8);
    for (int i=0;i<8;++i) {
        be16(body,12+i*8,i%4+1); be16(body,14+i*8,dynamic && i==4 ? 12100 : 12000);
        be32(body,16+i*8,500+i*500);
    }
    return tag("PQTZ",24,body);
}
QByteArray grid2()
{
    QByteArray body(44+8*2, '\0'); be32(body,4,0x01000002);
    be16(body,12,1); be16(body,14,12000); be32(body,16,500);
    be16(body,20,4); be16(body,22,12000); be32(body,24,4000);
    be32(body,28,8); return tag("PQT2",56,body);
}
QVector<QByteArray> tags(const QByteArray& bytes)
{
    QVector<QByteArray> result;
    for (quint32 p=get32(bytes,4);p<quint32(bytes.size());p+=get32(bytes,p+8))
        result.append(bytes.mid(p,get32(bytes,p+8)));
    return result;
}
QVector<QByteArray> untouched(const QByteArray& bytes)
{
    auto result=tags(bytes);
    result.erase(std::remove_if(result.begin(),result.end(),[](const auto& t) {
        return t.startsWith("PCOB") || t.startsWith("PCO2");
    }),result.end());
    return result;
}
struct Fixture {
    QTemporaryDir temporary;
    QString root=temporary.path()+"/USB";
    QString dir=root+"/PIONEER/USBANLZ/000";
    QString dat=dir+"/ANLZ0000.DAT", ext=dir+"/ANLZ0000.EXT", extra=dir+"/ANLZ0000.2EX";
    rekordbox::Track track;
    Fixture() {
        QDir().mkpath(dir); QDir().mkpath(root+"/Contents"); QDir().mkpath(root+"/PIONEER/rekordbox");
        save(root+"/Contents/test.wav","audio must never change");
        save(root+"/PIONEER/rekordbox/export.pdb","legacy database must never change");
        save(root+"/PIONEER/rekordbox/exportLibrary.db","modern database must never change");
        save(dat,anlz({pathTag(),grid(),basicCue(),tag("PWAV",20,QByteArray::fromHex("000000040001000001020304")),tag("ZZZZ",12,"opaque datum")}));
        save(ext,anlz({pathTag(),grid2(),extendedCue(),tag("PWV5",12,"waveform pixels"),tag("PSSI",12,"song structure")}));
        save(extra,anlz({tag("PWV7",12,"three band waveform"),tag("PWVC",12,"waveform settings")}));
        track.id=1; track.durationSec=120; track.audioPath=root+"/Contents/test.wav"; track.analysisPath=dat;
    }
    rekordbox::Analysis analysis() const { return rekordbox::AnalysisReader{}.readRelatedReadOnly(dat,root).analysis; }
    QByteArray revision() const { return rekordbox::AnalysisWriter::revision(root,track); }
};
}
bool runRekordboxWriteTests(const QByteArray& indexFixture)
{
    using namespace rekordbox;
    bool ok=true;
    Fixture f;
    AnalysisWriter writer;
    const auto beforeDat=read(f.dat),beforeExt=read(f.ext),beforeExtra=read(f.extra);
    auto desired=f.analysis();
    if (!check(desired.hotCues.size()==1,"fixture parses")) return false;
    desired.hotCues[0].positionSec=20.25;
    desired.hotCues[0].label=QString::fromUtf8("Drop α");
    desired.hotCues[0].color="#123ABC";
    Cue memory; memory.positionSec=14; memory.label="Memory"; memory.color="#123ABC";
    desired.memoryCues.append(memory);
    Cue loop; loop.kind=CueKind::Loop; loop.positionSec=30; loop.loopEndSec=34;
    desired.loops.append(loop);
    const auto rev=f.revision();
    auto denied=writer.write(f.root,f.track,rev,desired,0,[]{return false;});
    ok &= check(!denied.ok && read(f.dat)==beforeDat && read(f.ext)==beforeExt
                && !AnalysisWriter::hasPendingTransaction(f.root),"disabled writing changes nothing");
    auto changed=writer.write(f.root,f.track,rev,desired,0,[]{return true;});
    if (!check(changed.ok,qPrintable(changed.error))) return false;
    auto after=f.analysis();
    ok &= check(after.hotCues.size()==1 && after.hotCues[0].positionSec==20.25
        && after.hotCues[0].label==QString::fromUtf8("Drop α") && after.hotCues[0].color=="#123ABC"
        && after.memoryCues.size()==1 && after.loops.size()==1,"cue, comment, color and loop round trip");
    ok &= check(untouched(read(f.dat))==untouched(beforeDat) && untouched(read(f.ext))==untouched(beforeExt)
        && read(f.extra)==beforeExtra && read(f.ext).contains("opaque"),"waveforms and opaque bytes are preserved");
    ok &= check(read(f.root+"/Contents/test.wav")=="audio must never change"
        && read(f.root+"/PIONEER/rekordbox/export.pdb")=="legacy database must never change"
        && read(f.root+"/PIONEER/rekordbox/exportLibrary.db")=="modern database must never change",
        "audio and both library databases remain unchanged");
    auto stale=writer.write(f.root,f.track,rev,desired,0,[]{return true;});
    ok &= check(!stale.ok && stale.error.contains("externally"),"stale revisions are rejected");
    const auto stableRevision=f.revision();
    const auto bytesBeforeIndexConflict=read(f.dat);
    const auto indexPath=f.root+"/PIONEER/rekordbox/export.pdb";
    const auto indexBytes=read(indexPath);
    save(indexPath,indexBytes+" external export");
    const auto indexConflict=writer.write(f.root,f.track,stableRevision,after,0,[]{return true;});
    ok &= check(!indexConflict.ok && read(f.dat)==bytesBeforeIndexConflict,
                "changed library indexes invalidate a loaded editing session");
    save(indexPath,indexBytes);
    const auto cueDat=read(f.dat),cueExt=read(f.ext);
    auto shifted=writer.write(f.root,f.track,f.revision(),after,10,[]{return true;});
    ok &= check(shifted.ok,qPrintable(shifted.error));
    auto shiftedAnalysis=f.analysis();
    ok &= check(shiftedAnalysis.beats[0].positionSec==0.51 && shiftedAnalysis.beats[0].bpm==120,
        "static grid shifts without changing tempo");
    const auto shiftedTags=tags(read(f.ext));
    bool extendedMoved=false;
    for (const auto& t:shiftedTags) if(t.startsWith("PQT2"))
        extendedMoved=get32(t,28)==510 && get32(t,36)==4010;
    ok &= check(extendedMoved,"extended grid anchors move with the primary grid");
    for (const auto& t:tags(cueDat)) if(t.startsWith("PCOB")) ok &= check(tags(read(f.dat)).contains(t),"grid edits preserve cue bytes");
    for (const auto& t:tags(cueExt)) if(t.startsWith("PCO2")) ok &= check(tags(read(f.ext)).contains(t),"grid edits preserve extended cue bytes");
    auto noOpDat=read(f.dat),noOpExt=read(f.ext);
    auto noOp=writer.write(f.root,f.track,f.revision(),shiftedAnalysis,0,[]{return true;});
    ok &= check(noOp.ok && read(f.dat)==noOpDat && read(f.ext)==noOpExt,"no-op preserves entire containers");
    after=shiftedAnalysis; after.hotCues.clear(); after.memoryCues.clear(); after.loops.clear();
    auto removed=writer.write(f.root,f.track,f.revision(),after,0,[]{return true;});
    ok &= check(removed.ok && f.analysis().hotCues.isEmpty() && f.analysis().memoryCues.isEmpty()
                && f.analysis().loops.isEmpty(),"deletion removes cues from every related representation");

    Fixture dynamic;
    save(dynamic.dat,anlz({pathTag(),grid(true),basicCue()}));
    const auto dyn=read(dynamic.dat);
    auto dynamicEdit=writer.write(dynamic.root,dynamic.track,dynamic.revision(),dynamic.analysis(),10,[]{return true;});
    ok &= check(!dynamicEdit.ok && dynamicEdit.error.contains("Dynamic") && read(dynamic.dat)==dyn,"dynamic-grid shifts are rejected without writes");
    auto backwards=writer.write(f.root,f.track,f.revision(),f.analysis(),-1000,[]{return true;});
    ok &= check(!backwards.ok,"grid shifts beyond track bounds are rejected");

    Fixture bpmFixture;
    save(bpmFixture.root+"/PIONEER/rekordbox/export.pdb",indexFixture);
    QFile::remove(bpmFixture.root+"/PIONEER/rekordbox/exportLibrary.db");
    const auto bpmOriginalDat=read(bpmFixture.dat), bpmOriginalExt=read(bpmFixture.ext);
    const auto bpmOriginalPdb=read(bpmFixture.root+"/PIONEER/rekordbox/export.pdb");
    auto bpmResult=writer.write(bpmFixture.root,bpmFixture.track,bpmFixture.revision(),
                                bpmFixture.analysis(),0,[]{return true;},13500);
    if (!check(bpmResult.ok,qPrintable(bpmResult.error))) return false;
    const auto bpmGrid=bpmFixture.analysis();
    const auto bpmIndex=PdbReader{}.readReadOnly(bpmFixture.root+"/PIONEER/rekordbox/export.pdb");
    ok &= check(bpmIndex.ok && bpmIndex.tracks[0].bpm==135 && bpmGrid.beats[0].bpm==135
        && bpmGrid.beats[0].positionSec==0.5 && bpmGrid.hotCues[0].positionSec==10,
        "static BPM edits update both the library and grid without moving cues");
    const auto expectedGrid=retimeStaticGrid(AnalysisReader{}.readReadOnly(bpmFixture.dat).analysis.beats,13500,120);
    ok &= check(expectedGrid.ok && expectedGrid.beats.size()==bpmGrid.beats.size(),
                "retimed static grid covers the track at the new tempo");
    for (const auto& t:tags(bpmOriginalDat))
        if(!t.startsWith("PQTZ")) ok &= check(tags(read(bpmFixture.dat)).contains(t),"BPM edit preserves unrelated DAT sections");
    for (const auto& t:tags(bpmOriginalExt))
        if(!t.startsWith("PQT2")) ok &= check(tags(read(bpmFixture.ext)).contains(t),"BPM edit preserves unrelated EXT sections");
    const auto editedPdb=read(bpmFixture.root+"/PIONEER/rekordbox/export.pdb");
    int byteChanges=0;
    for(int i=0;i<editedPdb.size();++i) if(editedPdb[i]!=bpmOriginalPdb[i]) ++byteChanges;
    ok &= check(byteChanges>0 && byteChanges<=4 && editedPdb.size()==bpmOriginalPdb.size(),
                "legacy BPM edit changes only the existing four-byte BPM field");
    const auto dynBpm=writer.write(dynamic.root,dynamic.track,dynamic.revision(),dynamic.analysis(),0,[]{return true;},13000);
    ok &= check(!dynBpm.ok && read(dynamic.dat)==dyn,"dynamic BPM edits are rejected");
    Fixture bpmAbort;
    save(bpmAbort.root+"/PIONEER/rekordbox/export.pdb",indexFixture);
    QFile::remove(bpmAbort.root+"/PIONEER/rekordbox/exportLibrary.db");
    const auto abortDat=read(bpmAbort.dat),abortExt=read(bpmAbort.ext),abortPdb=read(bpmAbort.root+"/PIONEER/rekordbox/export.pdb");
    int bpmCalls=0;
    const auto abortedBpm=writer.write(bpmAbort.root,bpmAbort.track,bpmAbort.revision(),bpmAbort.analysis(),0,
                                      [&]{return ++bpmCalls<6;},14000);
    ok &= check(!abortedBpm.ok && read(bpmAbort.dat)==abortDat && read(bpmAbort.ext)==abortExt
        && read(bpmAbort.root+"/PIONEER/rekordbox/export.pdb")==abortPdb
        && !AnalysisWriter::hasPendingTransaction(bpmAbort.root),
        "aborted BPM transaction restores grid and library together");

#ifdef BROCKDJ_HAVE_SQLCIPHER
    Fixture modernBpm;
    save(modernBpm.root+"/PIONEER/rekordbox/export.pdb",indexFixture);
    const auto modernDb=modernBpm.root+"/PIONEER/rekordbox/exportLibrary.db";
    QFile::remove(modernDb);
    if (!check(createModernBpmTestDatabase(modernDb),"create encrypted BPM database")) return false;
    auto modernEdit=writer.write(modernBpm.root,modernBpm.track,modernBpm.revision(),modernBpm.analysis(),0,
                                 []{return true;},13500);
    ok &= check(modernEdit.ok,qPrintable(modernEdit.error));
    ok &= check(verifyModernBpmTestDatabase(modernDb,13500)
        && PdbReader{}.readReadOnly(modernBpm.root+"/PIONEER/rekordbox/export.pdb").tracks[0].bpm==135
        && modernBpm.analysis().beats[0].bpm==135,"BPM edits synchronize encrypted, legacy and analysis representations");
    ok &= check(!QFileInfo::exists(modernDb+"-wal") && !QFileInfo::exists(modernDb+"-shm")
        && !QFileInfo::exists(modernDb+"-journal"),"OneLibrary staging creates no database recovery sidecars on USB");
    const auto modernBefore=read(modernDb),modernDat=read(modernBpm.dat),modernPdb=read(modernBpm.root+"/PIONEER/rekordbox/export.pdb");
    int modernCalls=0;
    auto interruptedBpm=writer.write(modernBpm.root,modernBpm.track,modernBpm.revision(),modernBpm.analysis(),0,
                                     [&]{return ++modernCalls<7;},14000);
    ok &= check(!interruptedBpm.ok && read(modernDb)==modernBefore && read(modernBpm.dat)==modernDat
        && read(modernBpm.root+"/PIONEER/rekordbox/export.pdb")==modernPdb,
        "a cancelled encrypted BPM update restores all representations byte-for-byte");
#endif

    Fixture cancelled;
    auto cancelDesired=cancelled.analysis(); cancelDesired.hotCues[0].positionSec=50;
    const auto cancelDat=read(cancelled.dat),cancelExt=read(cancelled.ext);
    int calls=0;
    auto cancelledWrite=writer.write(cancelled.root,cancelled.track,cancelled.revision(),cancelDesired,0,
        [&]{return ++calls<4;});
    ok &= check(!cancelledWrite.ok && calls>=4 && read(cancelled.dat)==cancelDat
        && read(cancelled.ext)==cancelExt && !AnalysisWriter::hasPendingTransaction(cancelled.root),
        "revoked authorization between file commits restores the original files");

    Fixture damaged;
    save(damaged.ext,"damaged");
    const auto intactDat=read(damaged.dat);
    auto corrupt=writer.write(damaged.root,damaged.track,damaged.revision(),damaged.analysis(),0,[]{return true;});
    ok &= check(!corrupt.ok && read(damaged.dat)==intactDat,"corrupt sidecars refuse all writes");
    Fixture outside;
    outside.track.analysisPath=outside.temporary.path()+"/foreign.DAT";
    save(outside.track.analysisPath,beforeDat);
    ok &= check(outside.revision().isEmpty(),"out-of-device analysis paths are rejected");

    Fixture staging;
    const auto stagingJournal=staging.root+"/PIONEER/.brockdj-usb-edit";
    const auto stagingBytes=read(staging.dat);
    QDir().mkpath(stagingJournal);
    save(stagingJournal+"/0.bak",stagingBytes);
    const auto cleanedStaging=writer.recover(staging.root,[]{return true;});
    ok &= check(cleanedStaging.ok && read(staging.dat)==stagingBytes
        && !AnalysisWriter::hasPendingTransaction(staging.root),
        "interrupted backup preparation is recoverable without touching originals");

    Fixture interrupted;
    const auto journal=interrupted.root+"/PIONEER/.brockdj-usb-edit";
    QDir().mkpath(journal);
    const auto old=read(interrupted.dat),replacement=old+QByteArray("partial update");
    save(journal+"/0.bak",old); save(interrupted.dat,replacement);
    QJsonArray records {QJsonObject{{"path",QDir(interrupted.root).relativeFilePath(interrupted.dat)},
        {"old",QString::fromLatin1(sha(old))},{"new",QString::fromLatin1(sha(replacement))}}};
    save(journal+"/manifest.json",QJsonDocument(QJsonObject{{"version",1},{"files",records}}).toJson());
    auto recoveryDenied=writer.recover(interrupted.root,[]{return false;});
    ok &= check(!recoveryDenied.ok && read(interrupted.dat)==replacement,"reading does not trigger recovery writes");
    auto recovery=writer.recover(interrupted.root,[]{return true;});
    ok &= check(recovery.ok && read(interrupted.dat)==old && !AnalysisWriter::hasPendingTransaction(interrupted.root),
                "explicit recovery restores an interrupted commit");
    QDir().mkpath(journal);
    save(journal+"/0.bak",old);
    save(journal+"/manifest.json",QJsonDocument(QJsonObject{{"version",1},{"files",records}}).toJson());
    save(interrupted.dat,old+"external changes");
    recovery=writer.recover(interrupted.root,[]{return true;});
    ok &= check(!recovery.ok && read(interrupted.dat)==old+"external changes",
                "recovery never overwrites newer external changes");

    DeviceLibraryManager manager(false,nullptr);
    manager.setUsbLibraryAccess(false,false);
    manager.inspectTestMounts({f.root});
    QCoreApplication::processEvents();
    ok &= check(!manager.devices().isEmpty() && manager.devices()[0].toMap().value("readOnly").toBool()
        && !manager.devices()[0].toMap().value("readEnabled").toBool(),"reading switch keeps USB discovery but disables export browsing");
    manager.setUsbLibraryAccess(false,true);
    ok &= check(manager.devices()[0].toMap().value("readOnly").toBool(),"writing cannot be enabled without reading");

    // Exercise the real worker, per-deck sessions, request coalescing and shutdown.
    Fixture device;
    save(device.root+"/PIONEER/rekordbox/export.pdb",indexFixture);
    QFile::remove(device.root+"/PIONEER/rekordbox/exportLibrary.db");
    auto waitFor = [](const auto& condition) {
        QElapsedTimer timeout; timeout.start();
        while (!condition() && timeout.elapsed()<5000) {
            QCoreApplication::processEvents();
            QThread::msleep(2);
        }
        return condition();
    };
    auto service=std::make_unique<DeviceLibraryManager>(false,nullptr);
    service->inspectTestMounts({device.root});
    if (!check(waitFor([&]{return !service->devices().isEmpty()
              && service->devices()[0].toMap().value("trackCount").toInt()==1;}),"worker indexes synthetic USB"))
        return false;
    const auto id=service->devices()[0].toMap().value("id").toString();
    service->chooseDevice(id); service->chooseTracks();
    QVariantMap loaded;
    QObject::connect(service.get(),&DeviceLibraryManager::deckLoadReady,
        [&](const QString&,const QVariantMap& request){loaded=request;});
    service->requestDeckLoad(service->currentTracks()[0].toMap().value("trackId").toString(),"A");
    if (!check(waitFor([&]{return !loaded.isEmpty();}),"worker supplies trusted edit session")) return false;
    auto session=loaded.value("usbEditSession").toString();
    auto makeChanges=[&](double position) {
        auto hot=loaded.value("hotCues").toList();
        auto cue=hot[0].toMap(); cue["positionSec"]=position; hot[0]=cue;
        return QVariantMap{{"hotCues",hot},{"memoryCues",loaded.value("memoryCues")},
                           {"loops",loaded.value("loops")},{"gridOffsetMs",0}};
    };
    quint64 completed=0; bool success=false;
    QObject::connect(service.get(),&DeviceLibraryManager::usbEditsFinished,
        [&](const QString&,quint64 sequence,bool saved,const QString&){completed=sequence;success=saved;});
    const auto disabledBytes=read(device.dat);
    service->requestUsbEdits(session,1,makeChanges(21));
    ok &= check(completed==1 && !success && read(device.dat)==disabledBytes,"manager defaults to read-only");
    service->setUsbLibraryAccess(true,true);
    loaded.clear();
    service->requestDeckLoad(service->currentTracks()[0].toMap().value("trackId").toString(),"A");
    if (!check(waitFor([&]{return !loaded.isEmpty();}),"reload activates an authorized editing session")) return false;
    session=loaded.value("usbEditSession").toString();
    service->requestUsbEdits(session,2,makeChanges(21));
    service->requestUsbEdits(session,3,makeChanges(22.5));
    ok &= check(service->usbWritesPending(),"pending metadata saves are exposed for eject guards");
    ok &= check(waitFor([&]{return completed==3;}) && success
        && device.analysis().hotCues[0].positionSec==22.5 && !service->usbWritesPending(),
        "coalesced worker edits save the latest snapshot");
    // Closing the application must drain an accepted save instead of losing it.
    auto tempoChanges=makeChanges(22.5); tempoChanges["bpm100"]=13500;
    service->requestUsbEdits(session,4,tempoChanges);
    ok &= check(waitFor([&]{return completed==4;}) && success && device.analysis().beats[0].bpm==135,
                "worker BPM edit updates the USB analysis");
    ok &= check(waitFor([&]{return !service->busy();}),"BPM edit refreshes the library index");
    auto afterTempo=makeChanges(25); afterTempo["bpm100"]=13500;
    service->requestUsbEdits(session,5,afterTempo);
    service.reset();
    ok &= check(device.analysis().hotCues[0].positionSec==25,"graceful shutdown flushes accepted USB edits");

    std::cout << "USB metadata safety tests " << (ok ? "passed" : "failed") << '\n';
    return ok;
}
