// SPDX-License-Identifier: GPL-3.0-or-later
// The Kinect adjustment window on its own, as upstream's launcher opens it (kinect_preview.h): the sensor, its picture
// and the skeletons, without the game. SFR_KINECT_MODEL=2 opens a Kinect v2 only; otherwise a v1 first, then a v2.
#include "kinect_preview.h"
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <thread>

int main() {
    const int model=sfr::kinect_selected_model();
    const bool chinese=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_CHINESE;
    auto window=sfr::KinectPreviewWindow::open(chinese,model);
    if (!window) { std::fprintf(stderr,"KINECT_TUNER opened=0\n"); return 1; }
    std::fprintf(stderr,"KINECT_TUNER opened=1 model=%d\n",model);
    while (!window->closed()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return 0;
}
