// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/title_stats.h"
#include <cmath>
#include <stdexcept>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live;
int main() {
    TitleNotice notice;notice.normal=L"Normal";notice.show(L"A:/screenshots/shot.png",10);
    CHECK(notice.text(10)==L"A:/screenshots/shot.png" && notice.active(10.999));
    notice.normal=L"New stats";CHECK(notice.text(10.5)==L"A:/screenshots/shot.png" && notice.text(11)==L"New stats");
    notice.show(L"Screenshot failed: disk full",11);CHECK(notice.active(11.999) && notice.text(12)==L"New stats");
    notice.show(L"Another shot",12);notice.show(L"Latest shot",12.5);CHECK(notice.active(13.49) && !notice.active(13.5));
    TitleStats stats;
    for(int i=0;i<30;++i)stats.frame(i==7?40.0:16.0);
    for(double g:{3.0,1.0,2.0,9.0})stats.gpu(g);
    auto s=stats.take(0.5);
    CHECK(s.frames==30 && std::fabs(s.fps-60.0)<1e-9);
    CHECK(std::fabs(s.avg_ms-(29*16.0+40.0)/30)<1e-9 && s.max_ms==40.0);
    CHECK(s.gpu_p50_ms==2.0); // lower median of {1,2,3,9}
    // The window resets after every take.
    s=stats.take(0.5);
    CHECK(s.frames==0 && s.fps==0 && s.max_ms==0 && s.gpu_p50_ms==0);
    stats.frame(8.0);stats.gpu(5.0);s=stats.take(0.25);
    CHECK(s.fps==4.0 && s.avg_ms==8.0 && s.max_ms==8.0 && s.gpu_p50_ms==5.0);
    CHECK(stats.take(0).fps==0);
    TitleStatsSnapshot t{30,60.0,16.8,40.0,2.0};
    CHECK(format_title_stats(L"SFR Core",t,2560,720,0)==L"SFR Core | 60 FPS | 16.8 ms (max 40.0) | GPU 2.0 ms | 2560×720");
    CHECK(format_title_stats(L"SFR Core",t,1280,720,12)==L"SFR Core | 60 FPS | 16.8 ms (max 40.0) | GPU 2.0 ms | 1280×720 | PSO 12");
    return 0;
}
