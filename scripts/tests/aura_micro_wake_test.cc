#include "micro_wake_score.h"

#include <cassert>

int main() {
    using namespace micro_wake;
    static_assert(kDefaultThreshold == 8500);
    ScoreWindow window;
    assert(window.Push(217) == 0);
    assert(window.Push(218) == 0);
    auto mean = window.Push(217);
    assert(mean == 652 && !MeetsThreshold(mean, 8500));
    mean = window.Push(218);
    assert(mean == 653 && MeetsThreshold(mean, 8500));
    assert(ConfidenceBasisPoints(mean) == 8503);
    window.Reset();
    assert(window.Push(255) == 0 && !MeetsThreshold(0, 8500));
    assert(window.Push(255) == 0);
    assert(window.Push(255) == 765);
    assert(ConfidenceBasisPoints(765) == 9961);

    StreamGeneration stream;
    auto old = stream.Current();
    assert(stream.Publish(old, mean));
    stream.Invalidate();
    assert(stream.Take(stream.Current()) == 0);
    assert(!stream.Publish(old, mean));
    auto current = stream.Current();
    assert(stream.Publish(current, mean));
    assert(stream.Take(current) == mean);
    assert(stream.Take(current) == 0);
    assert(!stream.Publish(old, 765));
}
