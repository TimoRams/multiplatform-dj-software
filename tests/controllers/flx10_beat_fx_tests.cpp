#include "controllers/flx10/Flx10BeatFxDisplay.h"

#include <QString>

#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

using namespace flx10;

namespace {

const auto kPrefix = QByteArray::fromHex("F00040050000040100");

bool require(bool condition, const char* text)
{
    if (!condition)
        std::cerr << "FAIL: " << text << '\n';
    return condition;
}

QByteArray captured(const char* body)
{
    return kPrefix + QByteArray::fromHex(body) + char(0xf7);
}

bool testCodec()
{
    bool ok = true;
    const auto checkText = [&](const char* value, const char* body) {
        const auto packet = beatfx::parameter(QByteArrayView(value));
        ok &= require(packet == captured(body), "parameter wire bytes match the expected seven-bit packing");
        ok &= require(beatfx::describe(packet) == QStringLiteral("Parameter: ") + QString::fromLatin1(value),
                      "parameter decodes symmetrically");
    };
    checkText("", "000B000000000000");
    checkText("1", "000B310000000000");
    checkText("2", "000B320000000000");
    checkText("4", "000B340000000000");
    checkText("50%", "000B356014010000");
    checkText("+4", "000B2B6800000000");
    checkText("1/4", "000B315E50010000");
    // Calculated vectors for extended and signed division labels.
    checkText("16", "000B316C00000000");
    checkText("+64", "000B2B6C50010000");
    checkText("-64", "000B2D6C50010000");
    checkText("+1/16", "000B2B623C096306");
    checkText("-1/16", "000B2D623C096306");
    ok &= require(beatfx::parameter("123456").isEmpty() && beatfx::parameter("\x7f").isEmpty(),
                  "invalid parameters are rejected");
    QByteArray bytes;
    for (int i = 0; i < 256; ++i)
        bytes.append(char(i));
    ok &= require(beatfx::unpack7Bit(beatfx::pack7Bit(bytes), 256) == bytes,
                  "packing round trips all byte values");
    ok &= require(!beatfx::unpack7Bit(QByteArray::fromHex("807f"), 1)
                      && !beatfx::unpack7Bit(QByteArray::fromHex("0002"), 1)
                      && !beatfx::unpack7Bit(QByteArray::fromHex("00"), 1),
                  "invalid high bits, padding and size are rejected");
    ok &= require(beatfx::mixerBpm(101.05) == captured("000C0000020707090000")
                      && beatfx::mixerBpm(120.05, 0, 1) == captured("000C0000020E0E050001")
                      && beatfx::mixerBpm(128.0) == captured("000C0000030200000000")
                      && beatfx::mixerBpm(140.0) == captured("000C000003060B000000"),
                  "mixer BPM matches the supplied vectors");
    ok &= require(beatfx::readBpm(QByteArray::fromHex("020E0E05")) == 120.05
                      && !beatfx::readBpm(QByteArray::fromHex("020E1E05")),
                  "BPM decoder validates each nibble");
    ok &= require(beatfx::describe(beatfx::mixerBpm(120.05, 0, 1))
                      == QStringLiteral("Mixer: 120.05 BPM, flags 00 01"),
                  "the BPM decoder reports both captured flag bytes");
    ok &= require(beatfx::mixerBpm(-1).isEmpty()
                      && beatfx::mixerBpm(655.36).isEmpty()
                      && !beatfx::mixerBpm(655.35).isEmpty()
                      && beatfx::mixerBpm(std::numeric_limits<double>::quiet_NaN()).isEmpty()
                      && beatfx::mixerBpm(120, 0, 128).isEmpty(),
                  "invalid BPM and flag bytes are rejected");
    ok &= require(beatfx::channelBpm(1, 100.92) == captured("1100000207060C")
                      && beatfx::channelBpm(1, 100.88) == captured("11000002070608")
                      && beatfx::channelBpm(2, 120.05) == captured("120000020E0E05")
                      && beatfx::channelBpm(3, 120.05) == captured("130000020E0E05")
                      && beatfx::channelBpm(4, 120.05) == captured("140000020E0E05")
                      && beatfx::channelBpm(5, 120.05).isEmpty(),
                  "channel BPM matches all five capture messages");
    ok &= require(beatfx::describe(beatfx::effectName("STEM ECHO")) == QStringLiteral("Experimental name: STEM ECHO"),
                  "experimental name uses the documented candidate packing");
    return ok;
}

struct Wire {
    qint64 time = 0;
    bool loseNext = false;
    std::vector<std::pair<qint64, QByteArray>> sent;
    void run(Flx10BeatFxDisplay& display, qint64 until)
    {
        for (; time < until; ++time)
            display.tick(time, [this](const QByteArray& packet, const QString&) {
                if (loseNext) {
                    loseNext = false;
                    return false;
                }
                sent.emplace_back(time, packet);
                return true;
            });
    }
};

bool testReplay()
{
    bool ok = true;
    Flx10BeatFxDisplay display;
    Wire wire;
    Flx10BeatFxDisplay::State state {3, 0, "1/4", 101.05, false};
    display.setExternalSession(true);
    display.start();
    display.update(state);
    wire.run(display, 80);
    wire.sent.clear();

    // Supplied 156.709 s slice. Velocity zero drops the old selector,
    // positive velocity updates the chosen slot. Loopbacks have the same
    // state, and are idempotent even before the input echo guard runs.
    const auto select = [&](const char* hex) {
        if (const auto effect = beatfx::decodeSelector(QByteArray::fromHex(hex), 0x20, 14)) {
            state.effect = *effect;
            state.parameter = "50%";
            display.update(state);
        }
    };
    select("942300");
    select("94247F");
    wire.run(display, 140);
    ok &= require(wire.sent.size() == 4, "effect change sends old off, new on, parameter and BPM");
    if (wire.sent.size() == 4)
        ok &= require(wire.sent[0].second == QByteArray::fromHex("942300")
                          && wire.sent[1].second == QByteArray::fromHex("94247F")
                          && wire.sent[2].second == captured("000B356014010000")
                          && wire.sent[3].second == beatfx::mixerBpm(101.05),
                      "replay preserves the verified selector and parameter order");

    select("94247F");
    wire.run(display, 180);
    ok &= require(wire.sent.size() == 4, "repeated state creates no feedback");
    wire.sent.clear();
    state.channel = beatfx::decodeSelector(QByteArray::fromHex("94127F"), 0x10, 7).value_or(-1);
    state.bpm = 120.049;
    display.update(state);
    state.bpm = 120.05;
    display.update(state);
    wire.loseNext = true;
    wire.run(display, 265);
    ok &= require(wire.sent.size() == 4 && wire.sent[0].second == beatfx::selector(0x10, false)
                      && wire.sent[1].second == beatfx::selector(0x12, true)
                      && wire.sent.back().second == beatfx::mixerBpm(120.05)
                      && display.transmittedBpm() == QStringLiteral("120.05"),
                  "route changes coalesce and retry after unsuccessful sends");
    for (std::size_t i = 1; i < wire.sent.size(); ++i)
        ok &= require(wire.sent[i].first - wire.sent[i - 1].first >= 8, "packets are paced");

    for (int i = 0; i < 14; ++i)
        ok &= require(beatfx::decodeSelector(beatfx::selector(0x20 + i, true), 0x20, 14) == i,
                      "all fourteen selector positions decode");
    for (int i = 0; i < 7; ++i)
        ok &= require(beatfx::decodeSelector(beatfx::selector(0x10 + i, true), 0x10, 7) == i,
                      "all seven target positions decode");
    return ok;
}

bool testSession()
{
    bool ok = true;
    Wire wire;
    Flx10BeatFxDisplay display;
    display.update({1, 1, "1/4", 128.0, true});
    display.start();
    wire.run(display, 270);
    ok &= require(!wire.sent.empty() && wire.sent.front().second == captured("0301"),
                  "MIDI-only session starts with the observed gate");
    int polls = 0;
    for (const auto& entry : wire.sent)
        polls += entry.second == captured("5031");
    ok &= require(polls == 2 && display.keepAliveSent(), "keepalive runs at a quarter-second interval");
    ok &= require(display.enqueueManual(beatfx::effectName("ECHO")), "test command can be queued");
    display.stop();
    const auto previousSize = wire.sent.size();
    wire.run(display, 540);
    ok &= require(wire.sent.size() == previousSize && !display.keepAliveSent(), "disconnect cancels traffic and pending tests");

    display.start();
    wire.sent.clear();
    wire.run(display, 600);
    ok &= require(!wire.sent.empty() && wire.sent.front().second == captured("0301"),
                  "reconnect initializes and restores the current state");
    for (const auto& entry : wire.sent)
        ok &= require(entry.second != beatfx::effectName("ECHO"), "queued experimental sends do not survive a reconnect");
    display.setExternalSession(true);
    wire.sent.clear();
    wire.run(display, 900);
    for (const auto& entry : wire.sent)
        ok &= require(entry.second != captured("5031") && entry.second != captured("0301"),
                      "active HID session owns initialization and keepalive");
    return ok;
}

} // namespace

int main()
{
    const bool codec = testCodec();
    const bool replay = testReplay();
    const bool session = testSession();
    return codec && replay && session ? 0 : 1;
}
