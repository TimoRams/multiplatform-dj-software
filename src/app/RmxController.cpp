#include "RmxController.h"

#include "audio/rmx/RmxProcessor.h"
#include "deck/DjEngine.h"

#include <QDateTime>
#include <algorithm>
#include <cmath>

using namespace brockdj::rmx;

RmxController::RmxController(RmxProcessor& processor, QObject* parent)
    : QObject(parent), m_processor(processor)
{
    m_processor.setDeckMask(m_deckMask);
    m_timer.setInterval(25);
    connect(&m_timer, &QTimer::timeout, this, &RmxController::tick);
    m_timer.start();
    publish();
}

void RmxController::publish()
{
    m_processor.setState(m_s);
    emit changed();
}

static float clamp01(double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); }
static float clampBipolar(double v) { return static_cast<float>(std::clamp(v, -1.0, 1.0)); }

void RmxController::setActive(bool on)
{
    if (m_active == on) return;
    m_active = on;
    m_processor.setEnabled(on);
    if (!on) allOff();
    else emit changed();
}
// Using a button of the station switches it on; until then the normal effect system is all there is.
void RmxController::activate() { if (!m_active) setActive(true); }

void RmxController::setSourceInput(bool v) { m_s.sourceInput = v; publish(); }
void RmxController::setSourcePad(bool v) { m_s.sourcePad = v; publish(); }
void RmxController::setQuantize(bool v) { m_s.quantize = v; publish(); }
void RmxController::setSceneAmount(double v) { m_s.sceneAmount = clamp01(v); publish(); }
void RmxController::setSub1(double v) { m_s.sub1 = clamp01(v); publish(); }
void RmxController::setSub2(double v) { m_s.sub2 = clamp01(v); publish(); }
void RmxController::setLow(double v) { m_s.low = clampBipolar(v); publish(); }
void RmxController::setMid(double v) { m_s.mid = clampBipolar(v); publish(); }
void RmxController::setHi(double v) { m_s.hi = clampBipolar(v); publish(); }
void RmxController::setPad(int v)
{
    m_s.pad = static_cast<PadSource>(std::clamp(v, 0, static_cast<int>(PadSource::Count) - 1));
    publish();
}
void RmxController::setPadHold(bool v) { m_s.padHold = v; publish(); }
void RmxController::setPadPitch(double v) { m_s.padPitch = clampBipolar(v); publish(); }
void RmxController::setPadLevel(double v) { m_s.padLevel = clamp01(v); publish(); }
void RmxController::setRelease(int v)
{
    m_s.release = static_cast<ReleaseFx>(std::clamp(v, 0, static_cast<int>(ReleaseFx::Count) - 1));
    publish();
}
void RmxController::setOutputLevel(double v) { m_s.outputLevel = static_cast<float>(std::clamp(v, 0.0, 1.5)); publish(); }

void RmxController::setLever(double v)
{
    if (v > 0.05) activate();
    m_s.lever = clamp01(v);
    const bool pulled = m_s.lever > 0.05f;
    if (m_leverWasPulled && m_s.lever < 0.02f) {
        m_leverWasPulled = false;
        onLeverReturned(m_s);                  // the effects of the other sections end with the release
    } else if (pulled) {
        m_leverWasPulled = true;
    }
    publish();
}

void RmxController::pressScene(int scene)
{
    if (scene < 1 || scene >= static_cast<int>(SceneFx::Count)) return;
    activate();
    ::brockdj::rmx::pressScene(m_s, static_cast<SceneFx>(scene));
    publish();
}
void RmxController::pressIsolate(int mode)
{
    if (mode < 1 || mode >= static_cast<int>(IsolateFx::Count)) return;
    activate();
    ::brockdj::rmx::pressIsolate(m_s, static_cast<IsolateFx>(mode));
    publish();
}

void RmxController::padDown(double position)
{
    activate();
    m_s.padTouched = true;
    m_s.padPosition = clamp01(position);
    publish();
}
void RmxController::padMove(double position)
{
    m_s.padPosition = clamp01(position);
    publish();
}
void RmxController::padUp()
{
    m_s.padTouched = false;
    publish();
}

void RmxController::selectRoll() { activate(); m_s.pad = PadSource::Roll; publish(); }

void RmxController::drumHit(int source)
{
    if (source < 1 || source > 4) return;
    activate();
    m_s.pad = static_cast<PadSource>(source);
    if (m_overdubKey) {                         // OVERDUB held: take this sound out of the loop
        m_overdubCombo = true;
        m_processor.clearOverdub(static_cast<PadSource>(source));
        publish();
        return;
    }
    if (m_holdKey) {                            // HOLD held: only choose the sound, or mute it in the loop
        m_holdCombo = true;
        if (m_s.overdub == Overdub::Running) m_processor.toggleOverdubMute(static_cast<PadSource>(source));
        publish();
        return;
    }
    if (m_s.overdub == Overdub::Standby) m_s.overdub = Overdub::Running;   // the first hit starts the loop
    m_processor.setState(m_s);
    m_processor.hit(static_cast<PadSource>(source));
    emit changed();
}

void RmxController::pressOverdub()
{
    activate();
    m_s.overdub = m_s.overdub == Overdub::Off ? Overdub::Standby : Overdub::Off;
    publish();
}
void RmxController::overdubDown() { m_overdubKey = true; m_overdubCombo = false; }
void RmxController::overdubUp()
{
    if (!m_overdubKey) return;
    m_overdubKey = false;
    if (!m_overdubCombo) pressOverdub();
}
void RmxController::holdDown() { m_holdKey = true; m_holdCombo = false; }
void RmxController::holdUp()
{
    if (!m_holdKey) return;
    m_holdKey = false;
    if (!m_holdCombo) setPadHold(!m_s.padHold);
}
void RmxController::toggleDeck(int deck)
{
    if (deck < 0 || deck > 3) return;
    m_deckMask ^= (1 << deck);
    m_processor.setDeckMask(m_deckMask);
    emit changed();
}

void RmxController::deleteFromOverdub(int source)
{
    if (source >= 1 && source <= 4) m_processor.clearOverdub(static_cast<PadSource>(source));
}

void RmxController::tap()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lastTap > 0 && now - m_lastTap < 2000 && now - m_lastTap > 250) {
        m_manualBpm = std::clamp(60000.0 / static_cast<double>(now - m_lastTap), 40.0, 250.0);
        m_manual = true;
        m_bpm = m_manualBpm;
        emit clockChanged();
    }
    m_lastTap = now;
}
void RmxController::setBpm(double bpm)
{
    if (!std::isfinite(bpm)) return;
    m_manualBpm = std::clamp(bpm, 40.0, 250.0);
    m_manual = true;
    m_bpm = m_manualBpm;
    m_processor.setTempo(m_manualBpm);
    emit clockChanged();
}
void RmxController::useAuto() { m_manual = false; m_lastTap = 0; emit clockChanged(); }
void RmxController::nudge(int direction) { m_nudge = std::clamp(m_nudge + direction * 0.01, -0.25, 0.25); }

void RmxController::allOff()
{
    m_s.scene = SceneFx::None;
    m_s.isolate = IsolateFx::None;
    m_s.padHold = false;
    m_s.padTouched = false;
    m_s.overdub = Overdub::Off;
    m_s.lever = 0.0f;
    m_leverWasPulled = false;
    publish();
}

// The master deck gives tempo and the position in the bar: the deck that is the sync master, else the first one playing.
void RmxController::tick()
{
    DjEngine* master = nullptr;
    for (DjEngine* d : m_decks) if (d && d->property("syncMaster").toBool() && d->property("isPlaying").toBool()) { master = d; break; }
    if (!master) for (DjEngine* d : m_decks) if (d && d->property("isPlaying").toBool()) { master = d; break; }
    int led = 0;
    bool linked = false;
    if (master) {
        const double deckBpm = master->property("currentBpm").toDouble();
        const double phase = master->getBarPhase() * 4.0;
        if (deckBpm > 20.0 && std::isfinite(phase)) {
            linked = true;
            const double bpm = m_manual ? m_manualBpm : deckBpm;
            double at = std::fmod(phase + m_nudge + 4.0, 4.0);
            // A typed tempo differs from the deck, so the deck's position in the bar no longer fits: run free then.
            if (m_manual) m_processor.setTempo(bpm); else m_processor.setClock(bpm, at);
            if (std::abs(m_bpm - bpm) > 0.01) m_bpm = bpm;
            led = m_manual ? 0 : std::clamp(static_cast<int>(at) + 1, 1, 4);
        }
    } else {
        // No deck plays: the station keeps running on its own clock, like the real box.
        m_processor.setTempo(m_manual ? m_manualBpm : m_bpm);
    }
    const double peak = m_processor.outputPeak();
    if (led != m_beatLed || linked != m_linked || std::abs(peak - m_peak) > 0.02) {
        m_beatLed = led; m_linked = linked; m_peak = peak;
        emit clockChanged();
    }
}
