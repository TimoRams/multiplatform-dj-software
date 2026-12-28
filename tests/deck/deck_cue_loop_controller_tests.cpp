#include "deck/DeckCueLoopController.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
bool require(bool condition, const char* message)
{
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool near(double a, double b) { return std::abs(a - b) < 1e-9; }
}

int main()
{
    bool ok = true;
    DeckCueLoopController controller;

    const std::array<QString, DeckCueLoopController::kSlotCount> hotCueColors {
        QStringLiteral("#e04040"), QStringLiteral("#e08030"),
        QStringLiteral("#e0c030"), QStringLiteral("#40c040"),
        QStringLiteral("#3080e0"), QStringLiteral("#8040e0"),
        QStringLiteral("#e040a0"), QStringLiteral("#40c0c0")
    };
    const std::array<QString, DeckCueLoopController::kSlotCount> savedLoopColors {
        QStringLiteral("#30b050"), QStringLiteral("#3080e0"),
        QStringLiteral("#e08030"), QStringLiteral("#8040e0"),
        QStringLiteral("#e04040"), QStringLiteral("#40c0c0"),
        QStringLiteral("#e0c030"), QStringLiteral("#e040a0")
    };

    controller.beginTrack(7);
    ok &= require(controller.trackGeneration() == 7, "track generation is retained");
    ok &= require(controller.mainCue().positionSec == DeckCueLoopController::kUnsetMainCue,
                  "main cue resets to the unset sentinel");

    for (int i = 0; i < DeckCueLoopController::kSlotCount; ++i) {
        const auto index = static_cast<size_t>(i);
        ok &= require(controller.hotCues()[index].color == hotCueColors[index],
                      "hot-cue slots start with the canonical palette");
        ok &= require(controller.savedLoops()[index].color == savedLoopColors[index],
                      "saved-loop slots start with the canonical palette");
    }

    for (int i = 0; i < DeckCueLoopController::kSlotCount; ++i) {
        ok &= require(controller.setHotCue(i, i - 2.0), "all eight hot-cue slots can be set");
        ok &= require(controller.hotCues()[static_cast<size_t>(i)].set,
                      "set hot cue is visible in controller state");
    }
    ok &= require(!controller.setHotCue(-1, 0.0), "negative hot-cue index is rejected");
    ok &= require(!controller.setHotCue(8, 0.0), "out-of-range hot-cue index is rejected");
    ok &= require(!controller.setHotCue(0, std::numeric_limits<double>::infinity()),
                  "infinite hot-cue position is rejected");
    ok &= require(controller.setHotCue(0, -3.0, QStringLiteral("Intro"), QStringLiteral("#123456")),
                  "pre-roll hot cue with name and color is accepted");
    ok &= require(controller.clearHotCue(0), "hot cue can be cleared");
    ok &= require(controller.hotCues()[0].color == QStringLiteral("#123456"),
                  "clearing one hot cue preserves its chosen pad color");
    ok &= require(!controller.clearHotCue(0), "unchanged hot cue reports no change");
    controller.clearHotCues();
    for (int i = 0; i < DeckCueLoopController::kSlotCount; ++i) {
        const auto index = static_cast<size_t>(i);
        ok &= require(!controller.hotCues()[index].set
                          && controller.hotCues()[index].color == hotCueColors[index],
                      "full hot-cue reset restores empty slots and default colors");
    }

    ok &= require(controller.setLoop(-2.0, 2.0, 8.0), "pre-roll loop is accepted");
    ok &= require(controller.activeLoop().active && controller.activeLoop().inSet,
                  "loop activation state is consistent");
    ok &= require(controller.deactivateLoop(), "active loop can be deactivated");
    ok &= require(controller.reactivateLoop(), "valid inactive loop can be reactivated");
    ok &= require(!controller.setLoop(4.0, 3.0, 4.0), "inverted loop is rejected");
    ok &= require(!controller.setLoop(0.0, std::numeric_limits<double>::quiet_NaN(), 4.0),
                  "NaN loop boundary is rejected");
    ok &= require(controller.setLoop(0.0, 1.0, 1e9), "finite loop with oversized beat count is accepted");
    ok &= require(near(controller.activeLoop().lengthBeats, 4096.0), "loop beats clamp to maximum");

    ok &= require(controller.setSavedLoop(0, -1.0, 3.0, 8.0,
                                          QStringLiteral("Build"), QStringLiteral("#abcdef")),
                  "saved loop stores boundaries, name, and color");
    ok &= require(!controller.setSavedLoop(8, 0.0, 1.0, 1.0),
                  "invalid saved-loop index is rejected");
    ok &= require(controller.clearSavedLoop(0), "saved loop can be cleared");
    ok &= require(controller.savedLoops()[0].color == savedLoopColors[0],
                  "clearing a saved loop restores its canonical slot color");
    ok &= require(controller.setSavedLoop(1, 0.0, 2.0, 4.0),
                  "saved loop accepts omitted label and color");
    ok &= require(controller.savedLoops()[1].color == savedLoopColors[1],
                  "saved loop without a color receives the canonical slot color");
    controller.clearSavedLoops();
    for (int i = 0; i < DeckCueLoopController::kSlotCount; ++i) {
        const auto index = static_cast<size_t>(i);
        ok &= require(!controller.savedLoops()[index].set
                          && controller.savedLoops()[index].color == savedLoopColors[index],
                      "full saved-loop reset restores empty slots and default colors");
    }

    DeckCueLoopController::BeatGridSnapshot dynamicGrid{{0.0, 0.5, 1.1, 1.8}, 120.0, 0.0};
    ok &= require(near(DeckCueLoopController::quantizedBeatAt(0.9, dynamicGrid), 1.1),
                  "quantize uses dynamic beat-grid markers");
    ok &= require(near(DeckCueLoopController::beatDurationAround(1.2, dynamicGrid), 0.7),
                  "local beat duration follows the dynamic grid");
    ok &= require(near(DeckCueLoopController::nextBeatBoundaryAfter(1.1, dynamicGrid), 1.8),
                  "next boundary skips the current marker");
    const DeckCueLoopController::ActiveLoopState loop {true, true, 0.0, 0.5, 1};
    const auto moved = DeckCueLoopController::shiftedLoop(loop, 2.0, 2.5, dynamicGrid);
    ok &= require(moved && near(moved->inSec, 1.1) && near(moved->outSec, 1.8)
                      && near(moved->lengthBeats, 1.0),
                  "loop move translates both endpoints through a variable beat grid");
    if (moved) {
        const auto reversed = DeckCueLoopController::shiftedLoop(*moved, -2.0, 2.5, dynamicGrid);
        ok &= require(reversed && near(reversed->inSec, loop.inSec)
                          && near(reversed->outSec, loop.outSec),
                      "moving back restores both endpoints");
    }
    ok &= require(!DeckCueLoopController::shiftedLoop(loop, 2.0, 1.5, dynamicGrid)
                      && !DeckCueLoopController::shiftedLoop(loop, -200.0, 2.5, dynamicGrid)
                      && !DeckCueLoopController::shiftedLoop(loop, 2.0, 2.5, {}),
                  "loop move rejects out-of-track endpoints and missing grids");
    // The count-in before the first beat counts like the rest of the grid.
    const auto intoPreRoll = DeckCueLoopController::shiftedLoop(loop, -2.0, 2.5, dynamicGrid);
    ok &= require(intoPreRoll && near(intoPreRoll->inSec, -1.0) && near(intoPreRoll->outSec, -0.5),
                  "a loop can be moved back into the pre-roll");
    ok &= require(near(DeckCueLoopController::quantizedBeatAt(-0.6, dynamicGrid), -0.5)
                      && near(DeckCueLoopController::quantizedBeatAt(-0.8, dynamicGrid), -1.0)
                      && near(DeckCueLoopController::quantizedBeatAt(-100.0, dynamicGrid), -32.0),
                  "quantize snaps to the continued beats in the pre-roll");
    ok &= require(near(DeckCueLoopController::nextBeatBoundaryAfter(-0.6, dynamicGrid), -0.5)
                      && near(DeckCueLoopController::nextBeatBoundaryAfter(-0.2, dynamicGrid), 0.0),
                  "the next quantize boundary in the pre-roll is the next count-in beat");
    ok &= require(near(DeckCueLoopController::beatJumpTarget(-0.5, 2.0, dynamicGrid), 0.5)
                      && near(DeckCueLoopController::beatJumpTarget(0.0, -4.0, dynamicGrid), -2.0),
                  "beat jumps cross the first beat in both directions");
    const double dynamicJump = DeckCueLoopController::beatJumpTarget(0.25, 2.0, dynamicGrid);
    ok &= require(near(dynamicJump, 1.45),
                  "beat jump preserves phase across non-uniform grid intervals");
    ok &= require(near(DeckCueLoopController::beatJumpTarget(dynamicJump, -2.0, dynamicGrid),
                      0.25),
                  "opposite beat jumps return to the exact source phase");
    const double quantizedOrigin = DeckCueLoopController::nextBeatBoundaryAfter(0.25, dynamicGrid);
    ok &= require(near(DeckCueLoopController::beatJumpTarget(quantizedOrigin, 2.0, dynamicGrid),
                      1.8),
                  "quantized beat jump counts from the next source boundary");
    DeckCueLoopController::BeatGridSnapshot fallback{{}, 120.0, -0.25};
    ok &= require(near(DeckCueLoopController::quantizedBeatAt(-0.1, fallback), -0.25),
                  "fallback quantize preserves a negative first beat");
    double repeatedJump = 0.125;
    for (int i = 0; i < 1000; ++i)
        repeatedJump = DeckCueLoopController::beatJumpTarget(repeatedJump, 4.0, fallback);
    ok &= require(near(repeatedJump, 2000.125),
                  "repeated constant-tempo beat jumps do not accumulate drift");

    controller.scheduleCueJump(5.0, 2.0, 1.0);
    ok &= require(!controller.serviceCueJump(1.5), "pending cue waits for its beat boundary");
    ok &= require(controller.serviceCueJump(2.0) == 5.0, "pending cue fires at its boundary");
    controller.scheduleCueJump(6.0, 1.005, 1.017, true);
    ok &= require(!controller.serviceCueJump(1.019), "loop move waits for the next traversal");
    ok &= require(!controller.serviceCueJump(1.001), "short loop wrap does not fire before the raster point");
    ok &= require(controller.serviceCueJump(1.006) == 6.0, "wrapped loop move fires at the next raster point");
    controller.scheduleCueJump(9.0, 4.0, 3.0);
    controller.beginTrack(8);
    ok &= require(!controller.serviceCueJump(5.0), "track change invalidates old cue command");
    ok &= require(!controller.activeLoop().active && !controller.hotCues()[1].set,
                  "track change clears deck-local loop and cue state");

    for (int i = 0; i < 1000; ++i) {
        ok &= require(controller.setLoop(i * 0.01, i * 0.01 + 0.5, 1.0),
                      "rapid valid loop commands preserve state");
        controller.deactivateLoop();
        controller.reactivateLoop();
    }
    return ok ? 0 : 1;
}
