// Step 8 (docs/frame-interpolation.md): the pacer as the present thread
// drives it when it shows the images (pacing_probe.h), simulated on a
// steady 60 Hz logic clock.
#include "pacing_probe.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace {
int failures = 0;
void require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAILED: %s\n", message);
    ++failures;
}

struct Shown {
    uint64_t frame;
    double t, target, called;
    bool real;
};

struct Run {
    std::vector<Shown> shown;
    uint64_t dropped = 0, blends = 0, reals = 0, frames = 0;
};

// frames logic frames at 60 Hz on a display of hz (its refreshes on a
// lattice from 0); each blended image and real copy costs cost seconds of
// GPU time. Present calls are made exactly at their issue times.
Run simulate(double hz, int frames, double cost, bool queued = true) {
    using namespace sfr::pacing;
    PacingProbe pacer;
    std::ostringstream log;
    pacer.presenting(queued);
    pacer.display(hz, log);
    pacer.vblank(1 / hz, 0);
    Run run;
    uint32_t image = 0, count = 0;
    const double start = 10;
    for (int frame = 1; frame <= frames; ++frame) {
        const double now = start + frame / 60.0;
        // Everything due before this frame arrives.
        for (;;) {
            const double issue = pacer.next_issue();
            if (issue < 0 || issue >= now) break;
            PaceEntry entry;
            const auto turn = pacer.turn(issue, entry);
            if (turn == PaceTurn::drop) {
                ++run.dropped;
                continue;
            }
            require(turn == PaceTurn::show, "an image is shown at its issue time");
            if (turn != PaceTurn::show) break;
            pacer.presented(entry, issue, issue, ++count);
            run.shown.push_back({entry.frame, entry.t, entry.target, issue, entry.real});
        }
        pacer.arrive(now, uint64_t(frame), true, log);
        if (pacer.real_only()) continue;
        ++run.frames;
        pacer.blend_cost(cost);
        pacer.image_cost(cost);
        pacer.patch_cost(0.0005);
        auto plan = pacer.plan(now, frame > 1, true);
        for (uint32_t i = 0; i < plan.count; ++i) {
            auto slot = plan.slots[i];
            if (!pacer.admit(slot, now, !slot.real)) continue;
            if (slot.real) {
                pacer.real_queued(slot);
                ++run.reals;
            } else {
                pacer.started(slot, now);
                ++run.blends;
            }
            pacer.enqueue(image++, uint64_t(frame), slot);
        }
        if (frame > 1) pacer.real_submitted(now);
    }
    return run;
}

void at_144_hz() {
    const auto run = simulate(144, 600, 0.0025);
    require(run.frames == 600, "a 144 Hz display is not real only");
    const double blends = double(run.blends) / double(run.frames);
    std::printf("144 Hz: %.2f blends and %.2f real images a frame, %llu dropped\n", blends,
                double(run.reals) / double(run.frames), static_cast<unsigned long long>(run.dropped));
    require(blends > 1.5 && blends < 2.5, "about two blended images between two frames at 144 Hz");
    require(run.dropped == 0, "nothing is given up when every image is ready in time");
    const double period = 1.0 / 144;
    double last = -1;
    uint64_t frame = 0;
    double last_t = -1;
    bool lattice = true, spaced = true, ordered = true, issued = true;
    for (const auto& shown : run.shown) {
        if (shown.frame < 60) continue;  // the margin settles first
        const double refreshes = shown.target / period;
        lattice = lattice && std::abs(refreshes - std::round(refreshes)) < 1e-3;
        if (last >= 0) spaced = spaced && shown.target - last > period * 0.99;
        last = shown.target;
        // A queued Present is made during the refresh before its own.
        issued = issued && shown.called < shown.target && shown.called > shown.target - period;
        if (shown.frame != frame) {
            frame = shown.frame;
            last_t = -1;
        }
        if (!shown.real) {
            ordered = ordered && shown.t > last_t && shown.t >= 0 && shown.t < 1;
            last_t = shown.t;
        } else {
            ordered = ordered && shown.t == 1;
        }
    }
    require(lattice, "every image is shown on a refresh");
    require(spaced, "one image a refresh at most");
    require(ordered, "a frame's blended images go forward in t, before its real one");
    require(issued, "each Present is made a refresh before its target");
}

void at_60_hz() {
    const auto run = simulate(60, 120, 0.0025);
    require(run.frames == 0 && run.shown.empty(), "at 60 Hz the pacer leaves every frame to the plain present");
    const auto at_61 = simulate(61, 120, 0.0025);
    require(at_61.frames == 0, "61 Hz is real only too");
}

void slow_gpu() {
    // Each image costing most of a logic step: fewer blends, none late.
    const auto run = simulate(144, 600, 0.012);
    const double blends = double(run.blends) / double(run.frames);
    std::printf("144 Hz, 12 ms images: %.2f blends a frame\n", blends);
    require(blends < 1.5, "a slow GPU gets fewer blended images");
}

void late_image_gives_way() {
    using namespace sfr::pacing;
    PacingProbe pacer;
    std::ostringstream log;
    pacer.presenting(false);
    pacer.display(144, log);
    PaceSlot first{0.3, 1.000, false}, second{0.6, 1.007, false};
    pacer.enqueue(1, 1, first);
    pacer.enqueue(2, 1, second);
    PaceEntry entry;
    require(pacer.turn(0.990, entry) == PaceTurn::wait && pacer.queued() == 2, "an image waits for its issue time");
    require(pacer.turn(1.008, entry) == PaceTurn::drop && entry.image == 1, "an image whose refresh has gone gives way");
    require(pacer.turn(1.008, entry) == PaceTurn::show && entry.image == 2, "the next one is shown");
    require(pacer.turn(1.008, entry) == PaceTurn::none, "nothing is left");
    pacer.enqueue(3, 2, first);
    pacer.enqueue(4, 2, second);
    std::vector<uint32_t> freed;
    pacer.drop_all(freed);
    require(freed.size() == 2 && freed[0] == 3 && freed[1] == 4 && pacer.queued() == 0 && pacer.next_issue() < 0,
            "dropping the queue hands every image back");
}
// A composed window (his composition and flip_late): the composition clock
// runs at 60 Hz under a 144 Hz mode, and every image reaches the screen a
// refresh after its target.
void composed_window() {
    using namespace sfr::pacing;
    PacingProbe pacer;
    std::ostringstream log;
    pacer.presenting(true);
    pacer.display(144, log);
    for (int i = 1; i <= 40; ++i) {
        pacer.composition(1 + i / 60.0, false);
        pacer.display(144, log);  // the mode, reported again every frame
    }
    require(std::abs(pacer.refresh_hz() - 60) < 0.5, "a 60 Hz composition clock under a 144 Hz mode is the display");
    pacer.composition(2, true);
    require(std::abs(pacer.refresh_hz() - 144) < 0.5, "images that flip directly get the mode again");

    // Flips one refresh late: one alone is not a lag; a run of them is.
    const double period = 1 / 144.0;
    uint32_t count = 0;
    const auto show = [&](double target, double refreshes_late) {
        PaceEntry entry;
        entry.target = target;
        entry.issue = target - period;
        pacer.presented(entry, entry.issue, entry.issue, ++count);
        pacer.flip(count, target + refreshes_late * period, count);
    };
    for (int i = 0; i < 10; ++i) show(3 + i * period, 0);
    show(3 + 10 * period, 1);
    require(pacer.flip_lag() == 0, "a single late flip is not a lag");
    for (int i = 11; i < 60; ++i) show(3 + i * period, 1);
    require(pacer.flip_lag() == 1, "a run of flips a refresh late is a lag of one");
    for (int i = 60; i < 120; ++i) show(3 + i * period, 0);
    require(pacer.flip_lag() == 0, "flips on time again end the lag");
}
}  // namespace

int main() {
    composed_window();
    at_144_hz();
    at_60_hz();
    slow_gpu();
    late_image_gives_way();
    if (failures) return EXIT_FAILURE;
    std::puts("pacing present tests passed");
    return EXIT_SUCCESS;
}
