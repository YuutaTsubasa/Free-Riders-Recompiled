// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
// A real Kinect (v1 or v2) as the title's sensor: CORE_CAMERA=kinect, or upstream's launcher's SFR_CAMERA=kinect. The
// sensor module is upstream's (src/kinect); the bridge here follows upstream nui_hooks.cpp: the skeletons as the sensor
// gives them, the identity per sensor tracking id, and the depth and colour images through the title's image streams.
// The race then reads the title's own detectors, as on the console; the pads keep their menu buttons and voice words.
namespace core::kinect {
bool wanted();
// The sensor opened (starting it on first call when wanted).
bool active();
// The skeleton frame at `frame` (guest, 2736 bytes) from the sensor. False when there is no sensor, it sees nobody, or
// the pad was used just now (`manual`; the adjustment window still sees the sensor): the pads' player plays then.
// pause_allowed: a race with no menu, ring or dialog up, where the Pause Gesture may act (upstream pause_gesture_active).
bool write_skeleton(uint32_t frame, bool manual, bool pause_allowed);
// The Pause Gesture (upstream pause_gesture.h: the console's pose, or a Kinect v2's Stop Sign) held long enough by
// anyone in view since the last call: the input update hears START.
bool take_pause();
// The last frame gave the sensor's bodies (someone in view, or the adjustment window open).
bool tracking();
// The pad, keys or mouse were used just now (write_skeleton's `manual`): they play, whether or not anyone is in view.
bool manual();
// The player the pad stands in for while it plays (someone in view): the title follows a player by slot and tracking
// id, so the pad's skeleton goes out under the sensor body's, with its enrollment, and the cursor stays that player's.
struct StandIn { uint32_t tracking_id=0, slot=0, enrollment=0xFFFFFFFFu; };
bool stand_in(StandIn&);
// Where the player's raised right hand points on the menus' 1280x720 screen, straight from the sensor's joints (the arm's
// direction from the shoulder sideways, the hand's height against the shoulder up and down; upstream's fit,
// docs/touch-cursor.md), without the title's filtering. False when nobody is in view.
bool hand_point(float& x, float& y);
// A tracking id the sensor gave (NuiIdentityIdentify then goes to identify()).
bool sensor_id(uint32_t tracking_id);
// NuiIdentityIdentify for a sensor tracking id: the enrollment it gets (0 the profile, else a guest).
uint32_t identify(uint32_t tracking_id, bool has_profile);
}
