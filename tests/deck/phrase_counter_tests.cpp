#include "deck/PhraseCounter.h"

#include <cstdio>

using namespace brockdj::phrase;

namespace {

int g_failures = 0;

void expect(const char* what, bool condition)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++g_failures;
    }
}

} // namespace

int main()
{
    struct Marker { double positionSec; int beatInBar, barNumber; };
    std::vector<Marker> grid;
    auto at = [&](double t, int beat, int bar) {
        const auto result = counterAt(grid, t, 48000.);
        return result.beat == beat && result.bar == bar;
    };
    expect("unloaded", at(0,0,0));
    for (int i = 0; i < 80; ++i) grid.push_back({i * .5, i % 4 + 1, i / 4 + 1});
    expect("zero", at(0,1,1));
    expect("pre-roll", at(-.000001,4,-1) && at(-2,1,-1) && at(-4,1,-2));
    expect("half sample tolerance", at(.5 - 1e-11,2,1) && at(.5 - 1./48000,1,1));
    expect("seek, loop, scratch, reverse", at(17,3,9) && at(2,1,2) && at(1.99,4,1) && at(0,1,1));
    for (auto& marker : grid) marker.positionSec += 2;
    expect("delayed grid", at(0,0,0) && at(1.99,0,0) && at(2,1,1));
    grid.insert(grid.begin(), {{-0.5,4,0},{1,3,0},{1.5,4,0}});
    expect("pickup", at(1.5,4,-1) && at(2,1,1));
    expect("count-in does not contain zero", displayBar(-2)==-3 && displayBar(-1)==-2
        && displayBar(0)==-1 && displayBar(1)==1);
    grid[4].positionSec = 2.61;
    expect("variable grid", at(2.56,1,1) && at(2.61,2,1));
    grid[3].barNumber = 31;
    expect("imported numbering", at(2,1,31));
    grid.clear();
    expect("track replacement", at(2,0,0));
    for (int i=0; i<16; ++i) grid.push_back({i*.5-4, i%4+1, i/4-1});
    expect("signed downbeats", at(-4,1,-2) && at(-2,1,-1) && at(-.5,4,-1) && at(0,1,1) && at(2,1,2));
    for (int length : {4,7,8,16,32}) {
        auto local = withinPhrase(21,21+4*length,21+4*length-1);
        expect("irregular phrase",local.length == length && local.bar == length);
    }
    expect("local reset",withinPhrase(21.3,50,21.3).bar == 1);

    const std::vector<SegmentStart> segments {{0, 30}, {30, 90}, {90, 150}};
    auto l = locateSegment(segments, 10);
    expect("in first", l.current == 0 && l.next == 1);
    l = locateSegment(segments, 30);
    expect("on boundary", l.current == 1 && l.next == 2);
    l = locateSegment(segments, 120);
    expect("last has no next", l.current == 2 && l.next == -1);
    l = locateSegment({{5, 10}}, 1);
    expect("before first", l.current == -1 && l.next == 0);
    l = locateSegment({{90, 150}, {0, 30}, {30, 90}}, 10);
    expect("unsorted", l.current == 1 && l.next == 2);

    const double phrases[] {37, 46, 61};
    auto phrase = locatePhrase({30, 90}, phrases, 36);
    expect("first irregular phrase", phrase.startSeconds == 30 && phrase.endSeconds == 37);
    phrase = locatePhrase({30, 90}, phrases, 46);
    expect("exact phrase boundary", phrase.startSeconds == 46 && phrase.endSeconds == 61);
    phrase = locatePhrase({30, 90}, phrases, 89);
    expect("last irregular phrase", phrase.startSeconds == 61 && phrase.endSeconds == 90);

    expect("bars 0", barsUntil(0) == 0);
    expect("bars half beat", barsUntil(0.5) == 1);
    expect("bars exactly 4 beats", barsUntil(4.0) == 1);
    expect("bars 4.1 beats", barsUntil(4.1) == 2);
    expect("bars 16 beats", barsUntil(16.0) == 4);

    if (g_failures == 0)
        std::puts("phrase counter tests passed");
    return g_failures == 0 ? 0 : 1;
}
