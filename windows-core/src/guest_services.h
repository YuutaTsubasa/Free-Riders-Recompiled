// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
struct PPCContext;
namespace core {
// Allow an original success before diagnostic EOF, as the reference requires initialization.
struct MovieFinishProgress {
    unsigned successful=0;
    void observe(uint32_t status) { if (status==0 && successful<31) ++successful; }
    bool ready(uint64_t elapsed_ms) const {
        return successful>30 || (successful!=0 && elapsed_ms>10000);
    }
};

void xconfig(PPCContext&);
void game_region(PPCContext&);
void nui_status(PPCContext&);
void system_version(PPCContext&);
void winsock_startup(PPCContext&);
void notification_create(PPCContext&);
void notification_position(PPCContext&);
void notification_next(PPCContext&);
void notification_publish(uint32_t id, uint32_t parameter, bool when_drained=false);
// The title's own update counter (0x83E5385C, CLOCK_SAMPLE "updates"); 0 before the image data is committed.
uint32_t title_updates();
void system_ui(PPCContext&);
void system_ui_closed(PPCContext&);
// The Kinect troubleshooter (XamShowNuiTroubleshooterUI, the menus' Kinect Tuner): with a real Kinect the
// adjustment window over the game's sensor stands in (upstream kinect_tuner.h), XN_SYS_UI 1 until it closes, then 0.
// nui_kinect.cpp registers the window once its sensor opens; without one it is system_ui_closed. The Guide stays out.
void set_kinect_tuner(bool (*open)(), bool (*shown)());
void kinect_troubleshooter_ui(PPCContext&);
void system_ui_active(PPCContext&);
void nui_message_box(PPCContext&);
void message_box_extended(PPCContext&);
void device_selector(PPCContext&);
void user_xuid(PPCContext&);
void user_privilege(PPCContext&);
void user_profile_settings(PPCContext&);
void content_create(PPCContext&);
void content_creator(PPCContext&);
void content_close(PPCContext&);
void content_device_state(PPCContext&);
void content_device_data(PPCContext&);
void content_enumerator(PPCContext&);
void content_device_enumerator(PPCContext&);
void content_enumerate(PPCContext&);
void achievement_enumerator(PPCContext&);
void user_signin(PPCContext&);
void user_name(PPCContext&);
void input_state(PPCContext&);
void input_vibration(PPCContext&);
void multibyte_unicode(PPCContext&);
void message_start(PPCContext&);
void message_in_process(PPCContext&);
void message_start_extended(PPCContext&);
void event_set(PPCContext&);
void event_clear(PPCContext&);
void event_create(PPCContext&);
void semaphore_create(PPCContext&);
void semaphore_release(PPCContext&);
void wait_single(PPCContext&);
void wait_multiple(PPCContext&);
void kernel_wait(PPCContext&);
void kernel_event_set(PPCContext&);
void kernel_event_reset(PPCContext&);
void kernel_wait_multiple(PPCContext&);
uint64_t guest_system_time();
uint32_t complete_overlapped(uint32_t overlapped, uint32_t result);
bool close_native_object(PPCContext&);
std::shared_ptr<void> retain_native_event(uint32_t handle);
}
