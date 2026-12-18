#include <utility>
#include <bit>
#include "ppc_recomp_shared.h"
#include "diagnostic_hooks.h"
#include "nui_race.h"
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace harness {
using Hook = void (*)(PPCContext&, uint8_t*);
auto& hooks() { static std::unordered_map<std::string, Hook> value; return value; }
bool register_hook(const char* name, Hook hook) { hooks().emplace(name, hook); return true; }
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
sfr::GamepadState input;
constexpr uint32_t box = 0x10000000, original = 0x10001000;
constexpr uint32_t results = 0x10003000, entries = 0x10003100;
constexpr uint32_t selected = entries + 84, detector = 0x10004000;
constexpr uint32_t nui_box_global = 0x83E52F88, race_flag_global = 0x83E52F8C;
constexpr uint32_t existing_primary = 0x20, existing_secondary = 0x8;
unsigned original_side_calls = 0, manager_calls = 0;
bool sensor_body = false;
bool camera_active = false;
bool second_pad_present = false;
unsigned pose_calls = 0, air_calls = 0;
float train_hands[2] = {};  // the hand heights Metropolis's train update saw
uint64_t kinect_sequence = 0;
}

// Compile the real hooks, capturing their production registration names so a
// missing override reaches the original boundary just as it does in the game.
#undef SFR_HOOK
#define SFR_HOOK(name) PPC_FUNC(name); \
    static const bool name##_registered = harness::register_hook(#name, name); PPC_FUNC(name)
// The race-input hooks take the input lock in the game; here they register as above.
#undef SFR_INPUT_HOOK
#define SFR_INPUT_HOOK(name) SFR_HOOK(name)
#include "../src/nui_race_hooks.cpp"

namespace sfr {
GuestMemory* active_memory = nullptr;
bool camera_motion_active() { return harness::camera_active; }
uint64_t camera_pose_generation() { return 0; }
uint64_t camera_motion_clock_ns() { return 0; }
std::optional<GamepadState> second_player_pad() {
    return harness::second_pad_present ? std::optional(GamepadState{}) : std::nullopt;
}
GamepadState nui_gamepad() { return harness::input; }
bool nui_body_from_sensor() { return harness::sensor_body; }
uint64_t kinect_frame_generation() { return harness::kinect_sequence; }
void enter_function_observed(PPCContext&, const char*, uint32_t) {}
void guest_checkpoint_permit() {}
void call_indirect(PPCContext&, uint8_t*, uint32_t) {
    throw std::runtime_error("unexpected indirect guest call");
}
}

// The race consumer reads its body through the shared accessor (vtable[1]).
PPC_FUNC(__imp__sub_822C6200) {
    ctx.r3.u64 = sfr::active_memory->load<uint32_t>(ctx.r3.u32);
    harness::hooks().at("sub_82918418")(ctx, base);
}
PPC_FUNC(__imp__sub_82918418) { ctx.r3.u64 = sfr::active_memory->load<uint32_t>(ctx.r3.u32 + 4); }
PPC_FUNC(__imp__sub_822C63E8) { throw std::runtime_error("unexpected original lean filter"); }
PPC_FUNC(__imp__sub_82438930) { ++harness::manager_calls; }
PPC_FUNC(__imp__sub_822A6988) { ++harness::pose_calls; }
// Fixture for Metropolis Speedway's train update: what it sees of the body's hands.
PPC_FUNC(__imp__sub_8237BEF8) {
    const uint32_t record = sfr::active_memory->load<uint32_t>(harness::box + 0x78);
    harness::train_hands[0] = std::bit_cast<float>(sfr::active_memory->load<uint32_t>(record + 116));
    harness::train_hands[1] = std::bit_cast<float>(sfr::active_memory->load<uint32_t>(record + 180));
}

// Fixture for the original Side detector's observed result with the copied
// race pose: tracked hands recognize Side. This is a guest-code boundary,
// not an implementation of the replacement detector. The production manager
// and RaceInput decide whether that pose has tracked hands.
PPC_FUNC(__imp__sub_822CA6B0) {
    ++harness::original_side_calls;
    auto& m = *sfr::active_memory;
    const uint32_t record = m.load<uint32_t>(harness::box + 0x78);
    const uint32_t e = m.load<uint32_t>(ctx.r5.u32) + m.load<uint32_t>(ctx.r5.u32 + 8) * 84;
    if (m.load<uint32_t>(record + 740) == 2 && m.load<uint32_t>(record + 756) == 2) {
        m.store<uint32_t>(e + 4, m.load<uint32_t>(e + 4) | 0x400000);
        ctx.r3.u64 = 1;
    } else {
        m.store<uint32_t>(e + 20, m.load<uint32_t>(e + 20) | 0x2000);
        ctx.r3.u64 = 2;
    }
}

// Fixture for the original detector-group update (822A8AB0): the title's
// rider-state filter keeps only bit 0x400 of the working entry ([+16] +
// [+24] * 84), and the group publishes it as the entry at [+28].
PPC_FUNC(__imp__sub_822A8AB0) {
    auto& m = *sfr::active_memory;
    const uint32_t group = ctx.r3.u32, entries = m.load<uint32_t>(group + 16);
    const uint32_t working = entries + m.load<uint32_t>(group + 24) * 84;
    m.store<uint32_t>(working + 4, m.load<uint32_t>(working + 4) & 0x400);
    const uint32_t published = entries + m.load<uint32_t>(group + 28) * 84;
    for (uint32_t i = 0; i < 84; i += 4) m.store<uint32_t>(published + i, m.load<uint32_t>(working + i));
}

#define UNUSED_ORIGINAL(address) PPC_FUNC(__imp__sub_##address) { \
    throw std::runtime_error("unexpected original detector " #address); }
// A real Kinect's race: these originals never recognize a crouch or jump,
// since no depth view reaches them.
PPC_FUNC(__imp__sub_822C9050) {
    if (!harness::sensor_body) throw std::runtime_error("unexpected original detector 822C9050");
    ctx.r3.u64 = 2;
}
UNUSED_ORIGINAL(822B60F8)
UNUSED_ORIGINAL(822C9E90)
UNUSED_ORIGINAL(822CB340)
PPC_FUNC(__imp__sub_822C8778) {
    if (!harness::sensor_body) throw std::runtime_error("unexpected original detector 822C8778");
    ctx.r3.u64 = 2;
}
UNUSED_ORIGINAL(822CB840)
UNUSED_ORIGINAL(822C8650)
UNUSED_ORIGINAL(822C9180)
UNUSED_ORIGINAL(822C9A80)
UNUSED_ORIGINAL(822CAF48)
UNUSED_ORIGINAL(822C9BF0)
UNUSED_ORIGINAL(822CB0B8)
UNUSED_ORIGINAL(822CA518)
UNUSED_ORIGINAL(822CBD28)
UNUSED_ORIGINAL(822CA810)
UNUSED_ORIGINAL(822CBF30)
UNUSED_ORIGINAL(822CAC90)
UNUSED_ORIGINAL(822C9938)
UNUSED_ORIGINAL(822CC2D0)
UNUSED_ORIGINAL(822CC590)
UNUSED_ORIGINAL(822CCD98)
UNUSED_ORIGINAL(822CD068)
UNUSED_ORIGINAL(822CDDB0)
UNUSED_ORIGINAL(822CC8F0)
UNUSED_ORIGINAL(822CDEE0)
UNUSED_ORIGINAL(822CD638)
UNUSED_ORIGINAL(822CD960)
UNUSED_ORIGINAL(822CD3F0)
UNUSED_ORIGINAL(822CE118)
UNUSED_ORIGINAL(822C8D88)
UNUSED_ORIGINAL(822CB9B8)
UNUSED_ORIGINAL(822B72E0)
PPC_FUNC(__imp__sub_822BFC58) { ++harness::air_calls; }
PPC_FUNC(__imp__sub_822C8958) { throw std::runtime_error("unexpected grouped detector"); }

namespace harness {
uint32_t invoke(const char* name, uint32_t source = 0) {
    PPCContext ctx;
    ctx.r3.u64 = detector;
    ctx.r4.u64 = source;
    ctx.r5.u64 = results;
    auto found = hooks().find(name);
    if (found != hooks().end()) found->second(ctx, sfr::active_memory->base());
    else if (std::string(name) == "sub_822CA6B0")
        __imp__sub_822CA6B0(ctx, sfr::active_memory->base());
    else throw std::runtime_error(std::string("unregistered hook ") + name);
    return ctx.r3.u32;
}

void frame(uint16_t buttons, int16_t left_y = 0) {
    input = {};
    input.buttons = buttons;
    input.thumb_ly = left_y;
    invoke("sub_82438930");
    auto& m = *sfr::active_memory;
    m.store<uint32_t>(selected + 4, existing_primary);
    m.store<uint32_t>(selected + 20, existing_secondary);
}

uint32_t primary() { return sfr::active_memory->load<uint32_t>(selected + 4); }
uint32_t secondary() { return sfr::active_memory->load<uint32_t>(selected + 20); }

// Observed suppression in the title's group detector (822C5BB0): a Side
// result removes crouch and jump. Keeping this rule is part of the contract.
uint32_t filtered() { const auto bits = primary(); return bits & ((bits & 0x400000) ? ~0x1203u : ~0u); }

void conflicting_action(uint16_t button, const char* action) {
    frame(0);
    frame(sfr::gamepad_button::a | button);
    invoke("sub_822CB840");
    invoke(action);
    invoke("sub_822CA6B0");
    require((primary() & 0x1000) && (primary() & 0x400000), "conflicting action must accompany charge");
    require((filtered() & 0x1000) == 0, "brake and kick must keep priority over charge");

    // Keep braking while releasing A, or release A and X together to kick.
    frame(button == sfr::gamepad_button::b ? button : 0);
    invoke("sub_822C9050");
    invoke(action);
    invoke("sub_822CA6B0");
    require((primary() & 0x200) && (primary() & 0x400000), "conflicting action must accompany jump");
    require((filtered() & 0x200) == 0, "brake and kick must keep priority over jump");
}

void crouch_jump(int16_t left_y) {
    frame(0);
    invoke("sub_822C8778"); // reset the detector's accumulated hold
    for (unsigned held = 1; held <= 6; ++held) {
        frame(sfr::gamepad_button::a, left_y);
        const uint32_t record = sfr::active_memory->load<uint32_t>(box + 0x78);
        require(sfr::active_memory->load<uint32_t>(record + 740) == 2 &&
                sfr::active_memory->load<uint32_t>(record + 756) == 2,
                "A must preserve tracked hands for other body consumers");
        const auto crouch = invoke("sub_822C8778");
        require(crouch == (held < 6 ? 0u : 1u), "crouch must recognize after six held frames");
        require(invoke("sub_822C9050") == 2, "held A must not jump");
        require(invoke("sub_822CA6B0") == 2, "A must not be classified as Side");
        require((primary() & 0x400000) == 0, "A must not produce Side's suppressing bit");
        require(secondary() == (existing_secondary | 0x2000), "inactive Side must preserve secondary bits");
        if (held == 6) require((filtered() & 0x1000) != 0, "charged crouch must survive the game filter");
        require((primary() & existing_primary) != 0, "detectors must preserve existing primary bits");
    }
    frame(0, left_y);
    require(invoke("sub_822C8778") == 2, "release must end crouch");
    require(invoke("sub_822C9050") == 1, "release must jump");
    require(invoke("sub_822CA6B0") == 2, "release must not become Side");
    require((filtered() & 0x200) != 0, "release jump must survive the game filter");
    frame(0);
    require(invoke("sub_822C9050") == 2 && (filtered() & 0x200) == 0, "jump release must last one frame");
}

void posture() {
    sfr::GuestMemory m;
    sfr::active_memory = &m;
    m.map(box, 0x10000);
    m.map(0x83E50000, 0x4000);
    m.map(0x82B04000, 0x4000);
    constexpr uint32_t manager = box + 0x5000, list = box + 0x5100;
    constexpr uint32_t p1 = box + 0x6000, p2 = box + 0x7000, ai = box + 0x8000;
    m.store<uint32_t>(nui_box_global, box);
    m.store<uint32_t>(box + 0x78, original);
    m.store<uint32_t>(race_flag_global, 1);
    m.store<uint32_t>(0x83E52FDC, manager);
    m.store<uint8_t>(0x82B0569F, 2);
    m.store<uint32_t>(manager + 20, 8);
    m.store<uint32_t>(manager + 36, list);
    m.store<uint32_t>(manager + 40, list + 12);
    m.store<uint32_t>(list, p1);
    m.store<uint32_t>(list + 4, p2);
    m.store<uint32_t>(list + 8, ai);
    frame(0);
    auto check = [&](uint32_t rider, uint32_t lr, uint32_t joint, bool forwarded) {
        PPCContext ctx;
        ctx.r3.u64 = rider;
        ctx.r4.u64 = joint;
        ctx.lr = lr;
        const auto before = pose_calls;
        auto hook = hooks().find("sub_822A6988");
        if (hook != hooks().end()) hook->second(ctx, m.base());
        else __imp__sub_822A6988(ctx, m.base());
        require(pose_calls == before + unsigned(forwarded),
                "tracked pose overlay must follow live local ownership and input source");
    };
    const std::pair<uint32_t, uint32_t> calls[] = {
        {0x822A46E0,2}, {0x822A46F4,5}, {0x822A4708,7}, {0x822A471C,9},
        {0x822A4730,6}, {0x822A4744,8}, {0x822A4758,10}};
    for (auto [lr,joint] : calls) {
        check(p1,lr,joint,false); check(p2,lr,joint,false); check(ai,lr,joint,true);
    }
    check(p1,0x12345678,2,true);
    check(p1,0x822A46E0,5,true);
    m.store<uint32_t>(p1 + 108, 3); // autopilot does not revoke ownership
    check(p1,0x822A46E0,2,false);
    sensor_body = true;
    check(p1,0x822A46E0,2,true); check(p2,0x822A46E0,2,true);
    sensor_body = false;
    camera_active = true;
    // Match player_of_record: local-count alone does not enable split input.
    check(p1,0x822A46E0,2,true); check(p2,0x822A46E0,2,true);
    second_pad_present = true;
    frame(0);
    const char* split = std::getenv("SFR_RACE_TWO_PLAYERS");
    const char* swap = std::getenv("SFR_RACE_PLAYERS_SWAP");
    const bool shared = split && *split == '0';
    const bool reversed = !shared && swap && *swap && *swap != '0';
    check(p1,0x822A46E0,2,!reversed);
    check(p2,0x822A46E0,2,shared || reversed);
    second_pad_present = false;
    frame(0); // disconnection does not revoke the latched routing
    check(p1,0x822A46E0,2,!reversed);
    check(p2,0x822A46E0,2,shared || reversed);
    m.store<uint8_t>(0x82B0569F, 1);
    check(p1,0x822A46E0,2,!reversed);
    check(p2,0x822A46E0,2,true);
    m.store<uint8_t>(0x82B0569F, 2);
    camera_active = false;
    m.store<uint32_t>(manager + 40, list + 4); // Loading has only initialized P1
    check(p1,0x822A46E0,2,false); check(p2,0x822A46E0,2,true);
    m.store<uint32_t>(list, ai); // old allocation is no longer owned
    check(p1,0x822A46E0,2,true); check(ai,0x822A46E0,2,false);
    m.store<uint32_t>(manager + 40, list + 3);
    check(ai,0x822A46E0,2,true);
    m.store<uint32_t>(0x83E52FDC, 0);
    check(ai,0x822A46E0,2,true);
    m.store<uint32_t>(0x83E52FDC, manager);
    m.store<uint32_t>(manager + 40, list + 4);
    m.store<uint32_t>(race_flag_global, 0);
    check(ai,0x822A46E0,2,true);
}

void run() {
    sfr::GuestMemory m;
    sfr::active_memory = &m;
    m.map(box, 0x5000);
    // Include the title globals with alignment valid on 16 KiB-page hosts.
    m.map(0x83E50000, 0x4000);
    m.store<uint32_t>(nui_box_global, box);
    m.store<uint32_t>(box + 0x78, original);
    m.store<uint32_t>(race_flag_global, 1);
    m.store<uint32_t>(results, entries);
    m.store<uint32_t>(results + 8, 1); // catch writes to the wrong 84-byte entry
    m.store<uint32_t>(original + 700, 0x12345678);

    crouch_jump(0);
    crouch_jump(-32768); // tracked hands from stick-down must not restore the bug
    const uint32_t record = m.load<uint32_t>(box + 0x78);
    require(record != original && m.load<uint32_t>(record + 700) == 0x12345678,
            "manager must preserve copied skeleton geometry");
    require(original_side_calls == 0, "pad racing must not delegate Side to the skeleton");

    frame(sfr::gamepad_button::b, -32768);
    require(invoke("sub_822CA6B0") == 1 && primary() == (existing_primary | 0x400000), "B must still recognize Side");
    require(secondary() == existing_secondary, "active Side must not report its opposite");
    require(invoke("sub_822C9BF0") == 1 && primary() == (existing_primary | 0x400100) &&
            m.load<uint8_t>(selected + 80) == 100, "B braking and strength must be preserved");

    for (const char* kick : {"sub_822CA518", "sub_822CBD28"}) {
        frame(0);
        frame(sfr::gamepad_button::x);
        require(invoke(kick) == 0, "X press must begin the kick");
        require(invoke("sub_822CA6B0") == 2 && primary() == (existing_primary | 0xC00000),
                "inactive Side must preserve X press bits, including shared 0x400000");
        frame(sfr::gamepad_button::x);
        require(invoke(kick) == 2 && primary() == existing_primary, "held X must not repeat its edge");
        frame(0);
        require(invoke(kick) == 1, "X release must fire the kick");
        require(invoke("sub_822CA6B0") == 2 && primary() == (existing_primary | 0x1400000),
                "inactive Side must preserve X release bits");
    }
    // Grab keeps how long B has been held at +72, as the original does.
    {
        const auto held = [&] { return std::bit_cast<float>(m.load<uint32_t>(detector + 72)); };
        frame(sfr::gamepad_button::b);
        frame(sfr::gamepad_button::b);
        require(invoke("sub_822CB0B8") == 1 && held() > 0 && m.load<uint8_t>(selected + 80) == 100,
                "B must grab and keep its hold time");
        const float first = held();
        frame(sfr::gamepad_button::b);
        require(invoke("sub_822CB0B8") == 1 && held() > first, "a longer grab must keep a longer hold time");
        frame(0);
        require(invoke("sub_822CB0B8") == 2 && held() == 0, "releasing B must clear the hold time");
    }

    // A reach is added to the group's published entry after the title's
    // filters, whatever the stick's up or down (Issue #339).
    {
        constexpr uint32_t group = box + 0x4400, group_entries = box + 0x4600;
        m.store<uint32_t>(group + 16, group_entries);
        m.store<uint32_t>(group + 24, 0);
        m.store<uint32_t>(group + 28, 1);
        m.store<uint32_t>(group + 0x194, box + 0x4800);
        const auto update = [&](int16_t rx, int16_t ry) {
            input = {};
            input.thumb_rx = rx;
            input.thumb_ry = ry;
            invoke("sub_82438930");
            m.store<uint32_t>(group_entries + 4, 0x20000400);
            PPCContext ctx;
            ctx.r3.u64 = group;
            hooks().at("sub_822A8AB0")(ctx, m.base());
            return m.load<uint32_t>(group_entries + 84 + 4);
        };
        require(update(-32767, 0) == 0xA0000400, "left reach must survive the filters");
        require(update(32767, 32767) == 0xC0000400, "right reach must survive with the stick also up");
        require(update(0, 32767) == 0x400, "no reach without the stick to one side");
        m.store<uint32_t>(race_flag_global, 0);
        require(update(-32767, 0) == 0x400, "outside a pad race the group's entry stands");
        m.store<uint32_t>(race_flag_global, 1);
        frame(0);
    }

    // The front-curve lean (+81) is answered in the selected entry, the one
    // Metropolis Speedway's train pole reads to move the rider along it, not
    // the one the second index names (Issue #339).
    {
        constexpr uint32_t second = entries + 2 * 84;
        m.store<uint32_t>(results + 12, 2);
        const auto lean = [&](int16_t lx) {
            input = {};
            input.thumb_lx = lx;
            invoke("sub_82438930");
            m.store<uint8_t>(selected + 81, 0);
            m.store<uint32_t>(selected + 20, existing_secondary);
            m.store<uint8_t>(second + 81, 0);
            invoke("sub_822CD3F0");
            return int(int8_t(m.load<uint8_t>(selected + 81)));
        };
        require(lean(-32767) == -100 && (secondary() & 0x800), "stick left must lean the selected entry left");
        require(lean(32767) == 100, "stick right must lean the selected entry right");
        require(lean(0) == 0 && secondary() == existing_secondary, "a centred stick must not lean");
        require(m.load<uint8_t>(second + 81) == 0 && m.load<uint32_t>(second + 20) == 0,
                "the second entry must not take the lean");
        m.store<uint32_t>(results + 12, 0);
        frame(0);
    }

    // Metropolis Speedway's train pole lets go of a rider whose hands are both
    // below the shoulders: a pad rider's hands are lowered (the skeleton's,
    // without the right stick up) but reach the shoulders for the train alone,
    // so the rider hangs on as with the No Kinect Patch (Issue #339).
    {
        frame(0);
        const uint32_t record = m.load<uint32_t>(box + 0x78);
        const auto f = [&](uint32_t offset) { return std::bit_cast<float>(m.load<uint32_t>(record + offset)); };
        m.store<uint32_t>(record + 116, std::bit_cast<uint32_t>(-0.15f));
        m.store<uint32_t>(record + 180, std::bit_cast<uint32_t>(0.8f));
        // The train's first rider reads its body through the shared accessor.
        constexpr uint32_t train = 0x10010000, rider = 0x10011000, link = 0x10013000, owner = 0x10013100,
                           vtable = 0x10013200;
        m.map(train, 0x4000);
        m.store<uint32_t>(train + 796, rider);
        m.store<uint32_t>(rider + 3220, link);
        m.store<uint32_t>(link + 324, link + 16);
        m.store<uint32_t>(link + 16, owner);
        m.store<uint32_t>(owner, vtable);
        m.store<uint32_t>(vtable + 4, 0x82918418);
        m.store<uint32_t>(owner + 4, record);
        PPCContext ctx;
        ctx.r3.u64 = train;
        train_hands[0] = 0;
        hooks().at("sub_8237BEF8")(ctx, m.base());
        require(train_hands[0] >= f(36) && train_hands[1] == 0.8f, "the train must see the hands at the shoulders");
        require(f(116) == -0.15f && f(180) == 0.8f, "the hands must be as they were after the train");
        // A body that is not one of ours (here: no riders) is left alone.
        m.store<uint32_t>(train + 796, 0);
        hooks().at("sub_8237BEF8")(ctx, m.base());
        require(train_hands[0] == -0.15f, "a train without our riders must see the hands as they are");
    }

    conflicting_action(sfr::gamepad_button::b, "sub_822C9BF0");
    conflicting_action(sfr::gamepad_button::x, "sub_822CA518");
    conflicting_action(sfr::gamepad_button::x, "sub_822CBD28");
    require(m.load<uint32_t>(entries + 4) == 0 && m.load<uint32_t>(entries + 20) == 0,
            "detectors must write only the selected result entry");

    m.store<uint32_t>(race_flag_global, 0);
    m.store<uint32_t>(original + 740, 2);
    m.store<uint32_t>(original + 756, 2);
    frame(0);
    require(m.load<uint32_t>(box + 0x78) == original, "leaving race must restore original body");
    require(invoke("sub_822CA6B0") == 1 && original_side_calls == 1 && (primary() & 0x400000),
            "outside pad racing Side must delegate to the original detector");
    require(manager_calls > 0, "manager must continue invoking the original update");

    // A real Kinect tracks the player: the race reads the title's own body
    // record and detectors, whatever the pad does.
    sensor_body = true;
    memory().store<uint32_t>(original+768,original+900);
    memory().store<uint32_t>(original+900,2);
    memory().store<uint32_t>(original+904,42);
    m.store<uint32_t>(race_flag_global, 1);
    frame(sfr::gamepad_button::b, -32768);
    require(m.load<uint32_t>(box + 0x78) == original, "a sensor's body must stay the title's record");
    require(invoke("sub_822CA6B0") == 1 && original_side_calls == 2,
            "with a sensor the original detectors must run");

    // A real Kinect's race is the title's own depth view and detectors, as on
    // the console: nothing is made of the body's pose, so the lean pair the
    // title computed and the detectors' answers stand whatever the body does.
    const auto put = [&](uint32_t offset, float x, float y, float z) {
        m.store<uint32_t>(original + offset, std::bit_cast<uint32_t>(x));
        m.store<uint32_t>(original + offset + 4, std::bit_cast<uint32_t>(y));
        m.store<uint32_t>(original + offset + 8, std::bit_cast<uint32_t>(z));
    };
    const auto lean_pair = [&] {
        return std::pair{std::bit_cast<float>(m.load<uint32_t>(original + 640)),
                         std::bit_cast<float>(m.load<uint32_t>(original + 644))};
    };
    const std::pair titles{1.25f, 2.5f};
    const auto title_leans = [&] {
        m.store<uint32_t>(original + 640, std::bit_cast<uint32_t>(titles.first));
        m.store<uint32_t>(original + 644, std::bit_cast<uint32_t>(titles.second));
    };
    put(0, 0, 0, 2.2f);        // hip centre
    put(32, 0, 0.5f, 2.2f);    // shoulder centre
    put(224, -0.1f, -0.8f, 2.2f);
    put(288, 0.1f, -0.8f, 2.2f);
    title_leans();
    for (int i = 0; i < 60; ++i) { ++kinect_sequence; frame(0); }
    require(lean_pair() == titles, "the title's lean pair stands for an upright body");
    put(32, -0.3f, 0.5f, 2.2f);  // shoulders over one side of the hips
    for (int i = 0; i < 60; ++i) { ++kinect_sequence; frame(0); }
    require(lean_pair() == titles, "a body's roll does not write the lean pair");
    constexpr uint32_t source = detector + 0x800, object = detector + 0x900;
    m.store<uint32_t>(source, object);
    m.store<uint32_t>(object + 4, original);
    {
        PPCContext ctx;
        ctx.r3.u64 = source;
        hooks().at("sub_822C6200")(ctx, m.base());
    }
    require(lean_pair() == titles, "the race consumer reads the title's own lean");

    // The detectors answer from the title's depth view: a crouch or a rise in
    // the skeleton is not an answer.
    constexpr uint32_t vtable = detector + 0xA00;
    m.store<uint32_t>(object, vtable);
    m.store<uint32_t>(vtable + 4, 0x82918418);
    put(32, 0, 0.5f, 2.2f);
    for (int i = 0; i < 60; ++i) { ++kinect_sequence; frame(0); }
    require(invoke("sub_822C8778", source) == 2, "an upright sensor body does not crouch");
    put(0, 0, -0.4f, 2.2f);
    put(32, 0, 0.1f, 2.2f);
    put(224, -0.1f, -1.2f, 2.2f);
    put(288, 0.1f, -1.2f, 2.2f);
    for (int i = 0; i < 30; ++i) { ++kinect_sequence; frame(0); }
    m.store<uint32_t>(selected + 4, 0);
    require(invoke("sub_822C8778", source) == 2 && (primary() & 0x7000) == 0,
            "a skeleton's crouch must not reach the title");
    put(0, 0, 0, 2.2f);
    put(32, 0, 0.5f, 2.2f);
    for (int i = 0; i < 30; ++i) {
        ++kinect_sequence;
        frame(0);
        require(invoke("sub_822C9050", source) != 1 && !(primary() & 0x200), "a skeleton's rise must not jump");
    }
    sensor_body = false;
}

// A bike's air trick (Issue #489): at take-off the title's air update
// (822BFC58) starts a bike's trick only from a hand raised on one side, kept
// at the rider's +1613. A pad rider's turn of the left stick since take-off
// raises it, before the update runs; boards, the computer's riders, a
// webcam player and a hand already up are left to the title.
void bike_trick() {
    sfr::GuestMemory m;
    sfr::active_memory = &m;
    m.map(box, 0x10000);
    m.map(0x83E50000, 0x4000);
    m.map(0x82B04000, 0x4000);
    constexpr uint32_t manager = box + 0x5000, list = box + 0x5100;
    constexpr uint32_t racer = box + 0x6000, ai = box + 0x8000, state = box + 0x9000, group = box + 0x9200;
    constexpr uint32_t air = box + 0xA000, ai_air = box + 0xB000;
    m.store<uint32_t>(nui_box_global, box);
    m.store<uint32_t>(box + 0x78, original);
    m.store<uint32_t>(race_flag_global, 1);
    m.store<uint32_t>(0x83E52FDC, manager);
    m.store<uint8_t>(0x82B0569F, 1);
    m.store<uint32_t>(manager + 20, 8);
    m.store<uint32_t>(manager + 36, list);
    m.store<uint32_t>(manager + 40, list + 8);
    m.store<uint32_t>(list, racer);
    m.store<uint32_t>(list + 4, ai);
    // The racers' gear kind and detector group; the group's read entry is
    // the second (+28), where the trick detector's total (+56) is.
    for (uint32_t r : {racer, ai}) {
        m.store<uint32_t>(r + 3212, state);
        m.store<uint32_t>(r + 3220, group);
    }
    m.store<uint32_t>(group + 16, entries);
    m.store<uint32_t>(group + 28, 1);
    m.store<uint32_t>(results, entries);
    m.store<uint32_t>(results + 8, 1);
    m.store<uint32_t>(air + 1680, racer);
    m.store<uint32_t>(ai_air + 1680, ai);
    frame(0);
    const auto turn = [&](float degrees) {
        m.store<uint32_t>(selected + 56, std::bit_cast<uint32_t>(degrees));
    };
    const auto take_off = [&](uint32_t rider, uint32_t gear, uint8_t phase, uint8_t hand, float from, float to) {
        m.store<uint32_t>(state + 364, gear);
        m.store<uint8_t>(rider + 1602, phase);
        m.store<uint8_t>(rider + 1613, hand);
        m.store<uint32_t>(rider + 1596, std::bit_cast<uint32_t>(from));
        turn(to);
        PPCContext ctx;
        ctx.r3.u64 = rider;
        const auto before = air_calls;
        hooks().at("sub_822BFC58")(ctx, m.base());
        require(air_calls == before + 1, "the title's air update must run");
        return m.load<uint8_t>(rider + 1613);
    };
    require(take_off(air, 1, 1, 0, 10, 12) == 1, "a turn one way since take-off must raise a bike's first hand");
    require(take_off(air, 1, 1, 0, 10, 8) == 2, "a turn the other way, the second");
    require(take_off(air, 1, 1, 0, 10, 10.5f) == 0, "a turn short of a board's threshold raises no hand");
    require(take_off(air, 1, 1, 2, 10, 400) == 2, "a hand already up stays");
    require(take_off(air, 0, 1, 0, 10, 400) == 0, "a board's trick is the title's own");
    require(take_off(air, 2, 1, 0, 10, 400) == 0, "any other gear kind's trick is the title's own");
    require(take_off(air, 1, 0, 0, 10, 400) == 0, "on the ground nothing is raised");
    require(take_off(air, 1, 2, 0, 10, 400) == 0, "after the take-off nothing is raised");
    require(take_off(ai_air, 1, 1, 0, 10, 400) == 0, "a computer rider's bike is the title's own");
    // The trick detector's total from the stick: a turn of the left stick
    // reaches the air update as the turn since take-off.
    {
        const auto stick = [&](float degrees) {
            input = {};
            input.thumb_lx = int16_t(std::cos(degrees * 0.0174533f) * 32767);
            input.thumb_ly = int16_t(std::sin(degrees * 0.0174533f) * 32767);
            invoke("sub_82438930");
            invoke("sub_822C9938");
        };
        stick(0);
        const float from = std::bit_cast<float>(m.load<uint32_t>(selected + 56));
        for (float a = 0; a <= 90; a += 30) stick(a);
        const float to = std::bit_cast<float>(m.load<uint32_t>(selected + 56));
        require(to - from > 80, "a quarter turn of the stick must turn the detector's total");
        require(take_off(air, 1, 1, 0, from, to) == 1, "a stick turned during take-off must raise a bike's hand");
    }
    camera_active = true;
    require(take_off(air, 1, 1, 0, 10, 400) == 0, "a webcam player's bike is the title's own");
    camera_active = false;
    m.store<uint32_t>(race_flag_global, 0);
    frame(0);
    require(take_off(air, 1, 1, 0, 10, 400) == 0, "outside a pad race nothing is raised");
}
}

int main() {
    try {
        harness::run();
        harness::posture();
        harness::bike_trick();
        std::cout << "nui race hook tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
