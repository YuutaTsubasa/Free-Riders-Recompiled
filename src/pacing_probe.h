// Interpolated race frames (docs/frame-interpolation.md): his display-time
// pacer (src/pacing) run on our present thread. Step 4 ran it with the real
// frames' arrival times and only logged (SFR_INTERP_PACING=1); step 8 shows
// the images at its times (SFR_INTERP_PRESENT=1, the launcher's Smooth
// motion), his time_images and pace_enqueue.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ostream>
#include <vector>

namespace sfr::pacing {
// SFR_INTERP_PACING=1, or SFR_INTERP_PRESENT=1.
bool probe_enabled();
// SFR_INTERP_PRESENT=1: the blended images are shown.
bool present_enabled();

// His PacingDriver::Slot and Plan: an image to show at display time target
// (seconds, steady clock), blended at t between the two newest frames, or
// the real (newest) one.
struct PaceSlot {
    double t = 1, target = 0;
    bool real = false;
};
struct PacePlan {
    std::array<PaceSlot, 6> slots{};
    uint32_t count = 0;
};
// An image waiting for its Present (his PaceImage): the caller's image
// number, the frame it belongs to, its slot, when the Present call is to be
// made (issue) and when its frame reached the present thread.
struct PaceEntry {
    uint32_t image = 0;
    uint64_t frame = 0;
    double t = 1, target = 0, issue = 0, arrival = 0;
    bool real = false;
};
// The oldest image's turn (his image_turn): none waiting, not yet, given up
// (its refresh has gone and the next one is due), or show it now.
enum class PaceTurn : uint8_t { none, wait, drop, show };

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
    // frame that many times. Logging only.
    uint32_t planned_blends() const;

    // Showing the images (SFR_INTERP_PRESENT). queued: an image is shown at
    // the refresh after its Present call (D3D12 here), so the call is made
    // a refresh before its target; otherwise the call itself is the image
    // (Vulkan, immediate). From here on arrive() only feeds the clock and
    // the report: the caller plans.
    void presenting(bool queued);
    bool is_presenting() const;
    // At 61 Hz or less (or no rate known yet) every image is a real one: the
    // caller presents as it did without the pacer.
    bool real_only() const;
    double refresh_hz() const;
    // His plan, admit, started, real_queued and slot_lost (pacing_driver.h).
    PacePlan plan(double now, bool blend, bool on_line);
    bool admit(PaceSlot& slot, double now, bool patch);
    void started(const PaceSlot& slot, double now);
    void real_queued(const PaceSlot& slot);
    void slot_lost();
    // What the GPU costs, as measured: a blended image (a run of the kept
    // frame), the real one, a patch of the constants on the CPU; and when
    // the real frame's list was submitted.
    void blend_cost(double seconds);
    void image_cost(double seconds);
    void patch_cost(double seconds);
    void real_submitted(double now);
    // The composition clock (Windows: DwmGetCompositionTimingInfo).
    void vblank(double period, double last);
    // The images waiting, oldest first (his pace_queue).
    void enqueue(uint32_t image, uint64_t frame, const PaceSlot& slot);
    // can_show false: an image that would be shown stays (wait), as when the
    // swap chain has no room for another Present yet.
    PaceTurn turn(double now, PaceEntry& entry, bool can_show = true);
    double next_issue() const;  // < 0: none waiting
    size_t queued() const;
    // Leaves every waiting image unshown (a present outside the pacer, a
    // resize): their numbers are added to images.
    void drop_all(std::vector<uint32_t>& images);
    // The entry's Present was called at `called` and returned at `returned`.
    // count: the swap chain's present count after it (0: unknown).
    void presented(const PaceEntry& entry, double called, double returned, uint32_t count);
    // A flip the swap chain's statistics report: present count, when it
    // reached the screen and on which refresh.
    void flip(uint32_t count, double at, uint64_t refresh);
    // His composition and flip_lag (pacing_driver.h): every look at the
    // composition clock (direct: the swap chain's statistics are moving, so
    // its images flip directly), and how many refreshes late a composed
    // window shows every image.
    void composition(double last, bool direct);
    uint32_t flip_lag() const;
    // A due Present held back because the one before it has not flipped yet
    // (his pace_flip_pending): counted once per held image.
    void flip_held();
    // Whether the swap chain's statistics follow its Presents (direct
    // flips), as last judged: for the report.
    void direct(bool flips_directly);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace sfr::pacing
