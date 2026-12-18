#pragma once
// The part of upstream's nui_skeleton.h the sensor module reads: the title's NUI_SKELETON_FRAME layout and joint
// order. The pad's emulated skeleton is ours (nui_input.h), so the rest of upstream's header is not taken.
#include <array>
#include <cstdint>

namespace sfr {
class GuestMemory;
constexpr uint32_t nui_skeleton_frame_size = 2736;
constexpr uint32_t nui_skeleton_data_offset = 48, nui_skeleton_data_size = 448;
constexpr uint32_t nui_joint_count = 20;
constexpr uint32_t nui_tracked = 2;
using SkeletonJoints = std::array<std::array<float, 3>, 20>;
namespace nui_joint {
constexpr uint32_t hip_center = 0, spine = 1, shoulder_center = 2, head = 3;
constexpr uint32_t shoulder_left = 4, elbow_left = 5, wrist_left = 6, hand_left = 7;
constexpr uint32_t shoulder_right = 8, elbow_right = 9, wrist_right = 10, hand_right = 11;
constexpr uint32_t hip_left = 12, knee_left = 13, ankle_left = 14, foot_left = 15;
constexpr uint32_t hip_right = 16, knee_right = 17, ankle_right = 18, foot_right = 19;
}
}
