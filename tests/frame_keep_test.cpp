// Interpolated race frames, step 6: upload rings, released texture slots and
// the state changes around a kept list's run (src/frame_keep.h).
#include "frame_keep.h"
#include <algorithm>
#include <cstdio>
#include <vector>

using namespace sfr::interp;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

bool contains(const std::vector<uint32_t>& values, uint32_t value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

// Two frames: what the renderer always did. A slot released while frame N is
// recorded is free after N+1's present (N has completed by then); frames
// alternate between two rings.
void two_frames() {
    FrameLifetime life(2);
    CHECK(life.rings() == 2);
    std::vector<uint32_t> released{7}, free;
    CHECK(life.ring() == 0);
    life.submitted(released, free);  // present N
    CHECK(released.empty());
    CHECK(free.empty());
    CHECK(life.ring() == 1);
    life.submitted(released, free);  // present N+1
    CHECK(contains(free, 7));
    CHECK(life.ring() == 0);
}

// Three frames: frame N is run again while N+1 is shown and N+2 recorded, so
// its ring comes round only for N+3, and its slots are free after N+2's
// present (the guest has then waited for N+1, which was submitted after N's
// last run).
void three_frames() {
    FrameLifetime life(3);
    CHECK(life.rings() == 3);
    std::vector<uint32_t> released{7}, free;
    std::vector<uint32_t> rings{life.ring()};
    life.submitted(released, free);  // present N
    rings.push_back(life.ring());
    CHECK(free.empty());
    released.push_back(8);
    life.submitted(released, free);  // present N+1
    rings.push_back(life.ring());
    CHECK(free.empty());
    CHECK(life.held() == 2);
    life.submitted(released, free);  // present N+2
    rings.push_back(life.ring());
    CHECK(free == std::vector<uint32_t>{7});
    life.submitted(released, free);  // present N+3
    CHECK(contains(free, 8));
    CHECK(life.held() == 0);
    // N, N+1, N+2 each their own ring; N+3 takes N's again.
    CHECK((rings == std::vector<uint32_t>{0, 1, 2, 0}));
}

// A flush that waited for everything frees every slot at once and keeps the
// ring (it starts over from its beginning).
void completed() {
    FrameLifetime life(3);
    std::vector<uint32_t> released{1}, free;
    life.submitted(released, free);
    released = {2};
    life.submitted(released, free);
    released = {3};
    const uint32_t ring = life.ring();
    life.completed(released, free);
    CHECK(life.ring() == ring);
    CHECK(released.empty());
    CHECK(life.held() == 0);
    CHECK(contains(free, 1) && contains(free, 2) && contains(free, 3));
    CHECK(free.size() == 3);
}

struct Noted { void* resource; bool texture; uint32_t state; };

void textures() {
    int a = 0, b = 0, c = 0, buffer = 0;
    // a: 1 -> 2 -> 3, b: 5 -> 6, c: 9 (undefined) -> 4; a buffer is left out.
    const std::vector<Noted> noted{{&a, true, 1}, {&buffer, false, 0}, {&b, true, 5}, {&a, true, 2}, {&c, true, 9}};
    auto kept = kept_textures(noted);
    CHECK(kept.size() == 3);
    CHECK(kept[0].resource == &a && kept[0].first == 1);
    CHECK(kept[1].resource == &b && kept[1].first == 5);
    CHECK(kept[2].resource == &c && kept[2].first == 9);
    // Where the list left them, and where the present's barriers then put them.
    kept[0].last = 3; kept[0].now = 1;   // the present moved a back to where the list found it
    kept[1].last = 6; kept[1].now = 7;   // and b on to a third state
    kept[2].last = 4; kept[2].now = 4;
    const auto before = before_run(kept, 9);
    CHECK(before.size() == 1);
    CHECK(before[0].resource == &b && before[0].from == 7 && before[0].to == 5);
    const auto after = after_run(kept);
    CHECK(after.size() == 2);
    CHECK(after[0].resource == &a && after[0].from == 3 && after[0].to == 1);
    CHECK(after[1].resource == &b && after[1].from == 6 && after[1].to == 7);
}

void runs() {
    CHECK(kept_runs(1, -1) == 1);
    CHECK(kept_runs(3, -1) == 3);
    CHECK(kept_runs(1, 0) == 0);  // a 60 Hz display: the pacer shows real frames only
    CHECK(kept_runs(1, 2) == 2);
}
}  // namespace

int main() {
    two_frames();
    three_frames();
    completed();
    textures();
    runs();
    if (failures) return 1;
    std::puts("frame_keep: ok");
    return 0;
}
