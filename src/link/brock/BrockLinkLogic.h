#pragma once

#include <QUuid>
#include <QList>

#include <algorithm>
#include <vector>

#include "link/brock/BrockLinkProtocol.h"

// Pure decision logic for roles and player slots, shared by every instance so
// all of them reach the same conclusion from the same peer table.
namespace brocklink {

struct Member {
    QUuid instance;
    qint64 startMs = 0;
    ManualRole manualRole = ManualRole::Auto;
    int manualSlotBase = -1;
    QList<int> deckSlots;
    bool audioHub = false; // announces: all audio and MIDI of the group run here
    bool sharesLibrary = false; // announces: its track library can be browsed
};

// Lower rank wins: manual placement beats automatic, then the older instance.
inline bool outranks(const Member& a, const Member& b)
{
    const bool aManual = a.manualSlotBase >= 0;
    const bool bManual = b.manualSlotBase >= 0;
    if (aManual != bManual)
        return aManual;
    if (a.startMs != b.startMs)
        return a.startMs < b.startMs;
    return a.instance.toString() < b.instance.toString();
}

// The main device the group follows: among all instances that announce
// themselves as audio/MIDI hub the oldest wins. Everyone else (including a
// younger hub) plays no audio of its own and acts as a remote.
inline QUuid electHub(const Member& self, const std::vector<Member>& peers)
{
    const Member* best = self.audioHub ? &self : nullptr;
    for (const auto& p : peers) {
        if (!p.audioHub)
            continue;
        if (!best || p.startMs < best->startMs
            || (p.startMs == best->startMs && p.instance.toString() < best->instance.toString()))
            best = &p;
    }
    return best ? best->instance : QUuid();
}

// The instance that owns MIDI/controller handling. This is an application
// role and has nothing to do with the tempo master deck.
inline QUuid electMaster(const Member& self, const std::vector<Member>& peers)
{
    std::vector<const Member*> all{&self};
    for (const auto& p : peers)
        all.push_back(&p);
    auto best = [&](ManualRole wanted) -> const Member* {
        const Member* found = nullptr;
        for (const auto* m : all) {
            if (m->manualRole != wanted)
                continue;
            if (!found || m->startMs < found->startMs
                || (m->startMs == found->startMs && m->instance.toString() < found->instance.toString()))
                found = m;
        }
        return found;
    };
    if (const auto* m = best(ManualRole::Master))
        return m->instance;
    if (const auto* m = best(ManualRole::Auto))
        return m->instance;
    return {};
}

// Link slot (0..3 = A..D) for each of this instance's decks, -1 if none is free.
//  - 1 deck (single player): the chosen slot, else the lowest free one.
//  - 2 decks: alone they are A and B. Once peers exist an instance takes a
//    column: A+C or B+D, so two 2-deck players end up as A/C and B/D, and a
//    single player next to a 2-deck player gets B.
//  - 4 decks: A..D.
// `manualSlotBase` is the chosen slot (single) or the chosen column (2 decks).
inline QList<int> assignSlots(const Member& self, const std::vector<Member>& peers, int deckCount)
{
    QList<bool> taken(kMaxSlots, false);
    for (const auto& p : peers) {
        if (!outranks(p, self))
            continue;
        for (int slot : p.deckSlots)
            if (slot >= 0 && slot < kMaxSlots)
                taken[slot] = true;
    }
    const auto lowestFree = [&](int from) {
        for (int i = 0; i < kMaxSlots; ++i) {
            const int slot = (from + i) % kMaxSlots;
            if (!taken[slot])
                return slot;
        }
        return -1;
    };
    // Peers that share no decks (controller-only computers) do not count. Alone, the players are
    // always A (single), A+B (two decks) or A-D (four), whatever was chosen while linked.
    const bool alone = std::none_of(peers.begin(), peers.end(),
                                    [](const Member& p) { return !p.deckSlots.isEmpty(); });
    const int base = alone ? -1 : self.manualSlotBase;
    if (deckCount <= 0)
        return {};
    if (deckCount <= 1) {
        const int slot = lowestFree(base >= 0 ? base : 0);
        return {slot};
    }
    if (deckCount == 2) {
        if (alone)
            return {0, 1};
        const int preferred = base >= 0 ? base % 2 : 0;
        for (int i = 0; i < 2; ++i) {
            const int column = (preferred + i) % 2;
            if (!taken[column] && !taken[column + 2])
                return {column, column + 2};
        }
        const int first = lowestFree(0);
        if (first < 0)
            return {-1, -1};
        taken[first] = true;
        return {first, lowestFree(0)};
    }
    QList<int> result;
    for (int i = 0; i < kMaxSlots && i < deckCount; ++i)
        result.push_back(taken[i] ? -1 : i);
    return result;
}

} // namespace brocklink
