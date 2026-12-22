// Interpolated race frames, step 4 (docs/frame-interpolation.md): his
// display-time pacer (src/pacing) run on our present thread with the real
// frames' arrival times, logging only. Nothing is presented differently.
#pragma once
#include <cstdint>
#include <memory>
#include <ostream>

namespace sfr::pacing {
// SFR_INTERP_PACING=1.
bool probe_enabled();

// His headers stay in pacing_probe.cpp: files that include windows.h (its
// min and max macros) include only this.
class PacingProbe {
public:
    PacingProbe();
    ~PacingProbe();
    // A real frame's list reached the present thread (his pace_note): now in
    // seconds on a steady clock, frame its number, racing whether it was the
    // race proper (the only frames the pacer learns from).
    void arrive(double now, uint64_t frame, bool racing, std::ostream& log);
    // The display's refresh rate as the system reports it (0: unknown).
    void display(double hz, std::ostream& log);
    // How many blended images the plan of the last arrival holds (0 outside
    // the race proper, and at 61 Hz or less). SFR_INTERP_KEEP runs the kept
    // frame that many times.
    uint32_t planned_blends() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
