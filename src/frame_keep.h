// Interpolated race frames, step 6 (docs/frame-interpolation.md): keeping a
// race frame's recorded list runnable until the next real frame has been
// shown, so it can be run again later. Plain logic, tested without the game
// (tests/frame_keep_test.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace sfr::interp {

// The upload rings a frame's draws fill, and when the texture slots released
// while it was recorded may be given out again. With frames = 2 (as always
// before) a frame's ring and slots are free once the frame after it has been
// submitted and the frame itself has completed. With frames = 3 they stay one
// frame longer: a kept frame N is run again while the guest already fills
// frame N+2's ring, and its last run is only known to be done once N+1 has
// completed.
class FrameLifetime {
public:
    explicit FrameLifetime(uint32_t frames = 2) { reset(frames); }
    void reset(uint32_t frames) {
        stages_.assign(frames < 2 ? 1 : frames - 1, {});
        ring_ = 0;
    }
    uint32_t rings() const { return uint32_t(stages_.size() + 1); }
    // The ring the frame being recorded fills.
    uint32_t ring() const { return ring_; }
    // A frame was submitted, after the one before it had completed (a
    // present): released holds what this frame let go of. What may be used
    // again goes to free; the next frame takes the next ring.
    void submitted(std::vector<uint32_t>& released, std::vector<uint32_t>& free) {
        auto& oldest = stages_.back();
        free.insert(free.end(), oldest.begin(), oldest.end());
        oldest.clear();
        for (std::size_t i = stages_.size() - 1; i > 0; --i) stages_[i].swap(stages_[i - 1]);
        stages_[0].swap(released);
        released.clear();
        ring_ = (ring_ + 1) % rings();
    }
    // Everything submitted has completed (a flush that waited): every slot is
    // free, and the frame goes on filling its ring from the start.
    void completed(std::vector<uint32_t>& released, std::vector<uint32_t>& free) {
        for (auto& stage : stages_) {
            free.insert(free.end(), stage.begin(), stage.end());
            stage.clear();
        }
        free.insert(free.end(), released.begin(), released.end());
        released.clear();
    }
    // Slots still held, oldest stage last (for tests and logs).
    std::size_t held() const {
        std::size_t count = 0;
        for (const auto& stage : stages_) count += stage.size();
        return count;
    }

private:
    std::vector<std::vector<uint32_t>> stages_;
    uint32_t ring_ = 0;
};

// A texture a kept list moves: the state the list found it in (first), the
// one the list leaves it in (last), and the one the lists after it were
// recorded from (now: after the present's own barriers).
struct KeptTexture {
    void* resource = nullptr;
    uint32_t first = 0, last = 0, now = 0;
};

// The textures of a list's noted states (Plume's RenderCommandList::FirstState:
// resource, texture, state before each transition), each once, with the first
// state noted for it. Buffers are left out.
template <class Noted>
std::vector<KeptTexture> kept_textures(const std::vector<Noted>& noted) {
    std::vector<KeptTexture> out;
    std::unordered_set<void*> seen;
    for (const auto& entry : noted) {
        if (!entry.texture || !seen.insert(entry.resource).second) continue;
        out.push_back({entry.resource, entry.state, entry.state, entry.state});
    }
    return out;
}

struct StateChange {
    void* resource = nullptr;
    uint32_t from = 0, to = 0;
};

// Before a run: each texture goes back from where the lists after it left it
// to where the kept list found it. From undefined (Vulkan's UNDEFINED) the
// list's own barrier is valid whatever it finds, so nothing is needed.
inline std::vector<StateChange> before_run(const std::vector<KeptTexture>& textures, uint32_t undefined) {
    std::vector<StateChange> out;
    for (const auto& texture : textures)
        if (texture.first != undefined && texture.first != texture.now)
            out.push_back({texture.resource, texture.now, texture.first});
    return out;
}

// After a run: from where the kept list leaves each texture to where the
// lists recorded after it expect it.
inline std::vector<StateChange> after_run(const std::vector<KeptTexture>& textures) {
    std::vector<StateChange> out;
    for (const auto& texture : textures)
        if (texture.last != texture.now) out.push_back({texture.resource, texture.last, texture.now});
    return out;
}

// How many times a kept frame runs when the next real frame arrives:
// SFR_INTERP_KEEP's count, or with the pacer on (planned >= 0) as many as it
// plans blended images before the next logic frame.
inline uint32_t kept_runs(uint32_t fixed, int planned) {
    if (planned >= 0) return uint32_t(planned);
    return fixed;
}

}  // namespace sfr::interp
