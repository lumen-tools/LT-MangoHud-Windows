#pragma once
// Even movement for a frame-time graph. Windows reports frames in batches, some milliseconds apart and never regular; a
// graph that takes them as they come jumps by two, four, three frames. Here every frame gets its own time (the frame
// times are exact, so they are added up) and enters the graph a fixed moment later, when its time has come.
// No Windows in here: the same file is used by LT MangoHud Windows, Sidebar and the MangoHud RTSS Overlays.
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

struct frame_pacer {
    struct item { int64_t at; uint64_t ns; };
    std::deque<item> waiting;
    int64_t last = 0;                    // time of the newest frame (ns)

    void clear() { waiting.clear(); last = 0; }

    void add(int64_t now, const std::vector<uint64_t>& ns)
    {
        if (ns.empty()) return;
        int64_t sum = 0;
        for (uint64_t t : ns) sum += (int64_t)t;
        const int64_t start = now - sum;
        // By the clock only at first and after a gap.
        if (!last || last > start + 50000000 || last < start - 100000000) last = start;
        for (uint64_t t : ns) { last += (int64_t)t; waiting.push_back({ last, t }); }
        while (waiting.size() > 2000) waiting.pop_front();
    }

    size_t due(int64_t until) const
    {
        size_t n = 0;
        for (const item& i : waiting) { if (i.at > until) break; n++; }
        return n;
    }

    std::vector<uint64_t> take(size_t n)
    {
        std::vector<uint64_t> out;
        for (; n && !waiting.empty(); n--) { out.push_back(waiting.front().ns); waiting.pop_front(); }
        return out;
    }
};

// How many frames the graph moves with each picture of the game it is drawn into: always the same number (3 with
// Lossless Scaling x3), not 2, 4, 3 because a frame came just before or after the picture. Small errors are made up for
// slowly.
struct graph_stepper {
    double rate = 0, rest = 0;
    int seen = 0;

    void clear() { *this = graph_stepper{}; }

    // due: frames whose time has come by now, waiting ones only.
    size_t step(size_t due)
    {
        if (due > 40) { clear(); return due; }          // after a pause: at once
        if (seen < 8) {                                 // the first pictures: find the rate
            rate = (rate * seen + (double)due) / (seen + 1);
            seen++;
            return due;
        }
        const double ahead = (double)due - rate - rest; // what has come in excess of what this picture takes
        rate += 0.02 * ahead;
        if (rate < 0) rate = 0;
        const double want = rate + rest + 0.1 * ahead;
        const double n = std::floor(want + 0.5);
        rest = want - n;
        return n > 0 ? (size_t)n : 0;
    }
};
