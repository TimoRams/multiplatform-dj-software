#pragma once

#include "audio/rmx/RmxTypes.h"

#include <QObject>
#include <QTimer>
#include <array>

class DjEngine;
namespace brockdj::rmx { class RmxProcessor; }

// Control side of the RMX-style remix station: it owns the state, hands it to the audio processor and keeps
// the tempo and the beat position of the master deck flowing in. See docs/rmx.md.
class RmxController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY changed)   // the whole station; off at start
    Q_PROPERTY(bool sourceInput READ sourceInput WRITE setSourceInput NOTIFY changed)
    Q_PROPERTY(bool sourcePad READ sourcePad WRITE setSourcePad NOTIFY changed)
    Q_PROPERTY(bool quantize READ quantize WRITE setQuantize NOTIFY changed)
    Q_PROPERTY(int scene READ scene NOTIFY changed)                       // 0 none, 1..10 as in the ring
    Q_PROPERTY(double sceneAmount READ sceneAmount WRITE setSceneAmount NOTIFY changed)
    Q_PROPERTY(double sub1 READ sub1 WRITE setSub1 NOTIFY changed)
    Q_PROPERTY(double sub2 READ sub2 WRITE setSub2 NOTIFY changed)
    Q_PROPERTY(int isolate READ isolate NOTIFY changed)                   // 0 none, 1 isolator, 2 cut/add, 3 trans/roll, 4 gate/drive
    Q_PROPERTY(double low READ low WRITE setLow NOTIFY changed)
    Q_PROPERTY(double mid READ mid WRITE setMid NOTIFY changed)
    Q_PROPERTY(double hi READ hi WRITE setHi NOTIFY changed)
    Q_PROPERTY(int pad READ pad WRITE setPad NOTIFY changed)              // 0 roll, 1 kick, 2 snare, 3 clap, 4 hi-hat
    Q_PROPERTY(bool padTouched READ padTouched NOTIFY changed)
    Q_PROPERTY(bool padHold READ padHold WRITE setPadHold NOTIFY changed)
    Q_PROPERTY(double padPosition READ padPosition NOTIFY changed)
    Q_PROPERTY(double padPitch READ padPitch WRITE setPadPitch NOTIFY changed)
    Q_PROPERTY(double padLevel READ padLevel WRITE setPadLevel NOTIFY changed)
    Q_PROPERTY(int overdub READ overdub NOTIFY changed)                   // 0 off, 1 standby, 2 running
    Q_PROPERTY(int release READ release WRITE setRelease NOTIFY changed)  // 0 brake, 1 echo, 2 back spin
    Q_PROPERTY(double lever READ lever WRITE setLever NOTIFY changed)
    Q_PROPERTY(double outputLevel READ outputLevel WRITE setOutputLevel NOTIFY changed)
    Q_PROPERTY(double bpm READ bpm NOTIFY clockChanged)
    Q_PROPERTY(bool autoBpm READ autoBpm NOTIFY clockChanged)
    Q_PROPERTY(int beatLed READ beatLed NOTIFY clockChanged)              // 0 = stopped, else 1..4
    Q_PROPERTY(double outputPeak READ outputPeak NOTIFY clockChanged)
    Q_PROPERTY(int deckMask READ deckMask NOTIFY changed)                 // bit per deck routed through the station
    Q_PROPERTY(bool linked READ linked NOTIFY clockChanged)               // a deck gives the tempo

public:
    RmxController(brockdj::rmx::RmxProcessor& processor, QObject* parent = nullptr);
    void attachDecks(std::array<DjEngine*, 4> decks) { m_decks = decks; }

    bool active() const { return m_active; }
    bool sourceInput() const { return m_s.sourceInput; }
    bool sourcePad() const { return m_s.sourcePad; }
    bool quantize() const { return m_s.quantize; }
    int scene() const { return static_cast<int>(m_s.scene); }
    double sceneAmount() const { return m_s.sceneAmount; }
    double sub1() const { return m_s.sub1; }
    double sub2() const { return m_s.sub2; }
    int isolate() const { return static_cast<int>(m_s.isolate); }
    double low() const { return m_s.low; }
    double mid() const { return m_s.mid; }
    double hi() const { return m_s.hi; }
    int pad() const { return static_cast<int>(m_s.pad); }
    bool padTouched() const { return m_s.padTouched; }
    bool padHold() const { return m_s.padHold; }
    double padPosition() const { return m_s.padPosition; }
    double padPitch() const { return m_s.padPitch; }
    double padLevel() const { return m_s.padLevel; }
    int overdub() const { return static_cast<int>(m_s.overdub); }
    int release() const { return static_cast<int>(m_s.release); }
    double lever() const { return m_s.lever; }
    double outputLevel() const { return m_s.outputLevel; }
    double bpm() const { return m_bpm; }
    bool autoBpm() const { return !m_manual; }
    int beatLed() const { return m_beatLed; }
    double outputPeak() const { return m_peak; }
    bool linked() const { return m_linked; }
    int deckMask() const { return m_deckMask; }
    const brockdj::rmx::RmxState& state() const { return m_s; }

public slots:
    void setActive(bool on);
    void setSourceInput(bool v);
    void setSourcePad(bool v);
    void setQuantize(bool v);
    void setSceneAmount(double v);
    void setSub1(double v);
    void setSub2(double v);
    void setLow(double v);
    void setMid(double v);
    void setHi(double v);
    void setPad(int v);
    void setPadHold(bool v);
    void setPadPitch(double v);
    void setPadLevel(double v);
    void setRelease(int v);
    void setLever(double v);
    void setOutputLevel(double v);

    // Buttons
    void pressScene(int scene);          // 1..10: the same again switches off
    void pressIsolate(int mode);         // 1..4
    void padDown(double position);       // finger on the strip
    void padMove(double position);
    void padUp();
    void drumHit(int source);            // 1..4 kick, snare, clap, hi-hat (plays at once, selects it for the strip)
    void selectRoll();
    void pressOverdub();                 // short press: switch on/off
    void overdubDown();                  // held with a drum button: that sound is removed from the loop
    void overdubUp();
    void holdDown();                     // held with a drum button: choose the sound without playing it
    void holdUp();
    void toggleDeck(int deck);
    void deleteFromOverdub(int source);
    void tap();
    void setBpm(double bpm);             // typed tempo: used from now on, with or without a deck
    void useAuto();
    void nudge(int direction);
    void allOff();

signals:
    void changed();
    void clockChanged();

private:
    void publish();
    void tick();

    brockdj::rmx::RmxProcessor& m_processor;
    brockdj::rmx::RmxState m_s;
    std::array<DjEngine*, 4> m_decks {};
    QTimer m_timer;
    double m_bpm = 120.0;
    bool m_manual = false;
    double m_manualBpm = 120.0;
    qint64 m_lastTap = 0;
    double m_nudge = 0.0;
    int m_beatLed = 0;
    double m_peak = 0.0;
    bool m_linked = false;
    bool m_leverWasPulled = false;
    bool m_holdKey = false, m_holdCombo = false, m_overdubKey = false, m_overdubCombo = false;
    int m_deckMask = 0;   // no deck goes through it until chosen
    bool m_active = false;
    void activate();
};
