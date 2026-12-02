#pragma once
// The part of upstream's camera_debug.h the Kinect preview window draws with: the skeleton's bones.
#include "nui_skeleton.h"
#include <cstdint>
#include <span>
namespace sfr {
struct CameraDebugBone { uint32_t from, to; int side; }; // -1 left, +1 right, 0 centre
inline std::span<const CameraDebugBone> camera_debug_bones() {
    using namespace nui_joint;
    static constexpr CameraDebugBone bones[] = {
        {hip_center,spine,0},{spine,shoulder_center,0},{shoulder_center,head,0},
        {shoulder_center,shoulder_left,-1},{shoulder_left,elbow_left,-1},{elbow_left,wrist_left,-1},{wrist_left,hand_left,-1},
        {shoulder_center,shoulder_right,1},{shoulder_right,elbow_right,1},{elbow_right,wrist_right,1},{wrist_right,hand_right,1},
        {hip_center,hip_left,-1},{hip_left,knee_left,-1},{knee_left,ankle_left,-1},{ankle_left,foot_left,-1},
        {hip_center,hip_right,1},{hip_right,knee_right,1},{knee_right,ankle_right,1},{ankle_right,foot_right,1},
    };
    return bones;
}
}
