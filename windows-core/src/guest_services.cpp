// SPDX-License-Identifier: GPL-3.0-or-later
// Observable contracts from upstream fcf9b77 native_notifications.cpp,
// native_sync_objects.cpp, system_config.cpp, native_winsock.cpp,
// multibyte_unicode.cpp, nui_device_status.cpp and diagnostic_main.cpp (GPL-3.0).
#include <WinSock2.h>
#include "guest_services.h"
#include "guest_threads.h"
#include "guest_files.h"
#include "content_files.h"
#include "local_profile.h"
#include "achievements.h"
#include "input_script.h"
#include "runtime.h"
#ifdef CORE_IMPORT_METRICS
#include "guest_audio.h"
#endif
#include "boot2_state.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <unordered_map>
#include <string>
#include <array>
#include <climits>
#include <cstdlib>
#include <chrono>
#include <thread>

namespace core {
static void checked(uint32_t address, uint32_t size) {
    if (!address || !guest_thread->memory->is_committed(address,size))
        throw std::runtime_error("invalid XAM service guest buffer");
}
static bool overlaps(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) {
    return an && bn && uint64_t(a)<uint64_t(b)+bn && uint64_t(b)<uint64_t(a)+an;
}
struct NativeEvent {
    enum Kind { event, notification, semaphore } kind=notification;
    HANDLE native=nullptr;
    std::string name;
    uint32_t opens=1;
    struct Notification { uint32_t id, parameter; };
    uint64_t mask=0;
    uint32_t maximum_version=0;
    std::vector<Notification> items, deferred;
    // A drained listener's held-back items follow after this title update, or this host deadline if the
    // title stops updating (see notification_next).
    uint32_t deferred_update=0;
    std::chrono::steady_clock::time_point deferred_deadline{};
    ~NativeEvent() { if (native) CloseHandle(native); }
};
static std::mutex events_mutex;
uint32_t title_updates() {
    constexpr uint32_t counter=0x83E5385C;
    return guest_thread->memory->is_committed(counter,4) ? uint32_t(load(counter,4)) : 0;
}
static bool deferred_due(const NativeEvent& event) {
    return int32_t(title_updates()-event.deferred_update)>=0 || std::chrono::steady_clock::now()>=event.deferred_deadline;
}
static std::unordered_map<uint32_t,std::shared_ptr<NativeEvent>> events;
static uint32_t next_event=0x73000004;
static std::atomic<uint32_t> placement{0};
static std::shared_ptr<NativeEvent> event_at(uint32_t handle) {
    std::lock_guard lock(events_mutex);
    const auto found=events.find(handle);
    return found==events.end() ? nullptr : found->second;
}
std::shared_ptr<void> retain_native_event(uint32_t handle) {
    auto retained=event_at(handle);
    if (!retained || retained->kind!=NativeEvent::event) return {};
    return std::shared_ptr<void>(retained,retained->native);
}
static uint32_t signal(uint32_t handle) {
    const auto event=event_at(handle);
    if (!event) return 0xc0000008;
    if (event->kind!=NativeEvent::event) return 0xc0000024;
    if (!SetEvent(event->native)) throw std::runtime_error("native event signal failed");
    return 0;
}
bool close_native_object(PPCContext& ctx) {
    if (ctx.r3.u32<0x73000000 || ctx.r3.u32>=0x74000000) return false;
    std::lock_guard lock(events_mutex);
    const auto found=events.find(ctx.r3.u32);
    if (found==events.end()) ctx.r3.u64=0xc0000008;
    else {
        if (--found->second->opens==0) events.erase(found);
        ctx.r3.u64=0;
    }
    return true;
}
void event_set(PPCContext& ctx) {
    if (ctx.r4.u32) throw std::runtime_error("atomic previous event state is not implemented");
    const uint32_t handle=ctx.r3.u32;
    ctx.r3.u64=signal(handle);
    worker_event_signaled(handle,ctx.r3.u32);
}
void notification_create(PPCContext& ctx) {
    if (ctx.r4.u32>10) throw std::runtime_error("unsupported notification version");
    auto event=std::make_shared<NativeEvent>();
    event->mask=ctx.r3.u64; event->maximum_version=ctx.r4.u32;
    event->items.reserve(4096); event->deferred.reserve(4096);
    event->native=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if (!event->native) throw std::runtime_error("native notification event creation failed");
    std::lock_guard lock(events_mutex);
    const auto listeners=std::count_if(events.begin(),events.end(),[](const auto& entry) {
        return entry.second->kind==NativeEvent::notification;
    });
    if (listeners>=1024 || next_event>=0x74000000) throw std::runtime_error("notification handle capacity exhausted");
    const auto handle=next_event; next_event+=4;
    events.emplace(handle,std::move(event)); ctx.r3.u64=handle;
}
void notification_next(PPCContext& ctx) {
    checked(ctx.r5.u32,4); if (ctx.r6.u32) checked(ctx.r6.u32,4);
    std::lock_guard lock(events_mutex);
    const auto found=events.find(ctx.r3.u32);
    if (found==events.end() || found->second->kind!=NativeEvent::notification)
        throw std::runtime_error("invalid notification listener");
    auto& event=*found->second;
    if (event.items.empty() && !event.deferred.empty() && deferred_due(event)) {
        event.items.swap(event.deferred);
        if (!SetEvent(event.native)) throw std::runtime_error("notification signal failed");
        // End this pump before exposing the close, as in upstream native_notifications.cpp.
    } else {
        const auto item=ctx.r4.u32 ? std::find_if(event.items.begin(),event.items.end(),[&](const auto& item) {
            return item.id==ctx.r4.u32;
        }) : event.items.begin();
        if (item!=event.items.end()) {
            store(ctx.r5.u32,item->id,4); if (ctx.r6.u32) store(ctx.r6.u32,item->parameter,4);
#ifdef CORE_IMPORT_METRICS
            if (item->id==9) std::fprintf(stderr,"NUI_SYS_UI listener=0x%08X showing=%u\n",ctx.r3.u32,item->parameter);
#endif
            event.items.erase(item);
            // XN_SYS_UI close after open: the sign-in slot (82491458 states 10/11) samples the showing flag once a
            // title update, and two listeners can drain open and close in one update. A real panel stays up far
            // longer, so the close waits 10 title updates after the drain (2 s if the title stops updating). The
            // listener stays signaled meanwhile so the title keeps pumping.
            if (event.items.empty() && !event.deferred.empty()) {
                event.deferred_update=title_updates()+10;
                event.deferred_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            }
            else if (event.items.empty() && !ResetEvent(event.native)) throw std::runtime_error("notification reset failed");
            ctx.r3.u64=1; return;
        }
    }
    store(ctx.r5.u32,0,4); if (ctx.r6.u32) store(ctx.r6.u32,0,4); ctx.r3.u64=0;
}
void notification_publish(uint32_t id, uint32_t parameter, bool when_drained) {
    if (!id) throw std::runtime_error("notification ID zero is reserved");
    const auto accepts=[&](const NativeEvent& event) {
        return event.kind==NativeEvent::notification && (event.mask&(uint64_t{1}<<((id>>25)&63))) &&
            ((id>>16)&511)<=event.maximum_version;
    };
    std::lock_guard lock(events_mutex);
    for (const auto& [handle,event]:events)
        if (accepts(*event) && (when_drained ? event->deferred : event->items).size()>=4096)
            throw std::runtime_error("notification queue capacity exhausted");
    for (auto& [handle,event]:events) if (accepts(*event)) {
        (when_drained ? event->deferred : event->items).push_back({id,parameter});
        if (!when_drained && !SetEvent(event->native)) throw std::runtime_error("notification signal failed");
    }
}
// Upstream diagnostic_main.cpp:2060-2136: no profiles and no native adjustment window.
void system_ui(PPCContext& ctx) {
    notification_publish(9,1); notification_publish(9,0,true);
    std::fprintf(stderr,"NUI_SYSTEM_UI import=%s lr=0x%08X result=0 backend=no-profiles close=when-drained\n",
        guest_thread->last_import,uint32_t(ctx.lr));
    ctx.r3.u64=0;
}
void system_ui_closed(PPCContext& ctx) { ctx.r3.u64=0; }
static std::atomic<bool (*)()> kinect_tuner_open{nullptr}, kinect_tuner_shown{nullptr};
static std::jthread kinect_tuner_watch;
void set_kinect_tuner(bool (*open)(), bool (*shown)()) { kinect_tuner_shown.store(shown); kinect_tuner_open.store(open); }
static bool show_kinect_tuner(PPCContext& ctx) {
    const auto open=kinect_tuner_open.load();
    const auto shown=kinect_tuner_shown.load();
    if (!open || !shown) return false;
    const bool already=shown();
    if (!open()) return false;
    std::fprintf(stderr,"NUI_SYSTEM_UI import=%s lr=0x%08X result=0 backend=adjustment-window%s\n",
        guest_thread->last_import,uint32_t(ctx.lr),already ? " already-open" : "");
    if (!already) {
        // Upstream diagnostic_main.cpp show_system_guide: the system UI is up (XN_SYS_UI 1) until the window closes.
        kinect_tuner_watch={};
        notification_publish(9,1);
        kinect_tuner_watch=std::jthread([shown](std::stop_token stop) {
            while (!stop.stop_requested() && shown()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (stop.stop_requested()) return;
            notification_publish(9,0,true);
            std::fprintf(stderr,"NUI_KINECT_TUNER closed\n");
        });
    }
    ctx.r3.u64=0;
    return true;
}
void kinect_troubleshooter_ui(PPCContext& ctx) { if (!show_kinect_tuner(ctx)) system_ui_closed(ctx); }
// Derived from the headless panels: there is no host window; notification delivery is independent.
void system_ui_active(PPCContext& ctx) { ctx.r3.u64=0; }
static std::shared_ptr<void> overlapped_event(uint32_t overlapped) {
    if (!overlapped) return {};
    checked(overlapped,0x1c);
    if (load(overlapped+0x10,4)) throw std::runtime_error("XAM completion routines are unsupported");
    const uint32_t handle=uint32_t(load(overlapped+0xc,4));
    if (!handle) return {};
    auto event=retain_native_event(handle);
    if (!event) throw std::runtime_error("invalid XAM completion event");
    return event;
}
static uint32_t complete_overlapped(uint32_t overlapped, uint32_t result, const std::shared_ptr<void>& event, uint32_t count=0) {
    if (!overlapped) return result;
    store(overlapped,result,4); store(overlapped+4,count,4); store(overlapped+0x18,0,4);
    if (event && !SetEvent(event.get())) throw std::runtime_error("XAM completion signal failed");
    return 997;
}
uint32_t complete_overlapped(uint32_t overlapped, uint32_t result) {
    return complete_overlapped(overlapped,result,overlapped_event(overlapped));
}
static void message_box(PPCContext& ctx, uint32_t count, uint32_t buttons, uint32_t focus) {
    checked(ctx.r1.u32,96);
    const uint32_t result=uint32_t(load(ctx.r1.u32+84,4)), overlapped=uint32_t(load(ctx.r1.u32+92,4));
    if (!count || count>8) throw std::runtime_error("unsupported system message button count");
    checked(buttons,count*4); if (result) checked(result,4);
    auto event=overlapped_event(overlapped);
    uint32_t chosen=focus<count ? focus : 0;
    for (uint32_t i=0;i<count;++i) {
        const uint32_t label=uint32_t(load(buttons+i*4,4));
        bool signin=true;
        for (uint32_t c=0;c<7;++c) {
            if (uint64_t(label)+c*2+2>GuestMemory::size) throw std::runtime_error("invalid message button label");
            checked(label+c*2,2);
            if (load(label+c*2,2)!=uint16_t("Sign in"[c])) { signin=false; break; }
        }
        if (signin && chosen==i) chosen=(i+1)%count;
    }
    if (result) store(result,chosen,4);
    ctx.r3.u64=complete_overlapped(overlapped,0,event);
    std::fprintf(stderr,"NUI_MESSAGE_BOX buttons=%u chosen=%u result=0x%08X overlapped=0x%08X backend=no-profiles\n",
        count,chosen,result,overlapped);
}
void nui_message_box(PPCContext& ctx) { message_box(ctx,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32); }
// UIEx register positions are derived from sub_824D1FD0; completion follows the upstream NUI panel.
void message_box_extended(PPCContext& ctx) { message_box(ctx,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32); }
void device_selector(PPCContext& ctx) {
    checked(ctx.r8.u32,4);
    const uint32_t overlapped=ctx.r9.u32;
    auto event=overlapped_event(overlapped);
    store(ctx.r8.u32,1,4);
    ctx.r3.u64=complete_overlapped(overlapped,0,event);
}
void user_xuid(PPCContext& ctx) {
    if (!profile_for(ctx.r3.u32)) { ctx.r3.u64=0x525; return; }
    checked(ctx.r5.u32,8); store(ctx.r5.u32,local_profile().xuid,8); ctx.r3.u64=0;
}
void user_privilege(PPCContext& ctx) {
    checked(ctx.r5.u32,4); store(ctx.r5.u32,1,4); ctx.r3.u64=profile_for(ctx.r3.u32) ? 0 : 0x525;
}
// Offline achievements: the title's XDBF table is read from the loaded image (XEX resource table copy at
// 0x90010000, data inside the image), the unlocks live in <save>/<xuid>/achievements.json.
struct AchievementService {
    std::mutex mutex;
    bool tried=false;
    std::optional<ach::AchievementTable> table;
    std::unique_ptr<ach::AchievementStore> store;
};
static AchievementService& achievement_service() { static AchievementService service; return service; }
static bool achievements_ready(AchievementService& service) {
    if (service.tried) return service.table && service.store;
    service.tried=true;
    try {
        auto& memory=*guest_thread->memory;
        constexpr uint32_t header_address=0x90010000;
        if (!memory.is_committed(header_address,0x1000)) { std::fprintf(stderr,"ACH disabled: XEX header is not loaded\n"); return false; }
        uint8_t first[12]{}; memory.read(header_address,first,sizeof(first));
        const uint32_t header_size=uint32_t(first[8])<<24|uint32_t(first[9])<<16|uint32_t(first[10])<<8|first[11];
        std::vector<uint8_t> header(std::min<uint32_t>(header_size,0x10000));
        if (header.size()<0x1000 || !memory.is_committed(header_address,uint32_t(header.size()))) { std::fprintf(stderr,"ACH disabled: bad XEX header\n"); return false; }
        memory.read(header_address,header.data(),header.size());
        const auto xdbf=ach::read_title_xdbf(header,[&](uint32_t address,uint8_t* out,size_t size) {
            if (!memory.is_committed(address,uint32_t(size))) return false;
            memory.read(address,out,size); return true;
        });
        if (!xdbf) { std::fprintf(stderr,"ACH disabled: no XDBF resource in the image\n"); return false; }
        service.table=ach::parse_achievements(*xdbf);
        service.store=std::make_unique<ach::AchievementStore>(ach::store_path(save_directory(),local_profile().xuid),local_profile().xuid);
        service.store->load();
        std::fprintf(stderr,"ACH ready title=%08X achievements=%zu gamerscore=%u unlocked=%zu store=%s\n",service.table->title_id,
            service.table->items.size(),service.table->total_gamerscore(),service.store->snapshot().size(),service.store->path().string().c_str());
        return true;
    } catch (const std::exception& error) {
        service.table.reset(); service.store.reset();
        std::fprintf(stderr,"ACH disabled: %s\n",error.what());
        return false;
    }
}
// XUserWriteAchievements payload: {u32 count, u32 pointer to count x XUSER_ACHIEVEMENT{u32 user, u32 id}}.
static void record_achievements(uint32_t count,uint32_t array) {
    if (!local_profile().enabled || !count || !array) return;
    auto& service=achievement_service();
    std::vector<std::pair<const ach::Achievement*,uint64_t>> fresh;
    {
        std::lock_guard lock(service.mutex);
        if (!achievements_ready(service)) return;
        for (uint32_t i=0;i<std::min<uint32_t>(count,128);++i) {
            const uint32_t at=array+i*8;
            if (uint64_t(at)+8>GuestMemory::size || !guest_thread->memory->is_committed(at,8)) { std::fprintf(stderr,"ACH bad write list at=0x%08X\n",at); break; }
            const uint32_t user=uint32_t(load(at,4)),id=uint32_t(load(at+4,4));
            const auto* item=service.table->find(id);
            if (!profile_for(user) || !item) {
                std::fprintf(stderr,"ACH ignored user=%u id=%u reason=%s\n",user,id,item ? "user-not-signed-in" : "unknown-id");
                continue;
            }
            const uint64_t now=ach::current_filetime();
            switch (service.store->unlock(id,now)) {
            case ach::AchievementStore::Result::unlocked:
                std::fprintf(stderr,"ACH unlock id=%u name=%s gamerscore=%u\n",id,item->label.get(ach::language_english).c_str(),item->gamerscore);
                fresh.emplace_back(item,now); break;
            case ach::AchievementStore::Result::already_unlocked:
                std::fprintf(stderr,"ACH already id=%u name=%s\n",id,item->label.get(ach::language_english).c_str()); break;
            case ach::AchievementStore::Result::write_failed:
                std::fprintf(stderr,"ACH write failed id=%u store=%s\n",id,service.store->path().string().c_str()); break;
            }
        }
    }
    for (const auto& [item,time]:fresh) ach::notify_unlock(*item,time);  // toast hook (part 2)
}
static uint32_t unlocked_gamerscore() {
    auto& service=achievement_service();
    std::lock_guard lock(service.mutex);
    if (!local_profile().enabled || !achievements_ready(service)) return 0;
    uint32_t total=0;
    for (const auto& [id,time]:service.store->snapshot()) if (const auto* item=service.table->find(id)) total+=item->gamerscore;
    return total;
}
// XamUserCreateAchievementEnumerator(title, user, xuid, detail flags, first index, count, &bytes, &handle).
// The reference title does not import it; kept for builds/titles that do.
void achievement_enumerator(PPCContext& ctx) {
    const uint32_t title=ctx.r3.u32,user=ctx.r4.u32,flags=ctx.r6.u32,first=ctx.r7.u32,count=ctx.r8.u32,size=ctx.r9.u32,output=ctx.r10.u32;
    const uint64_t xuid=ctx.r5.u64;
    if (!count || !size || !output) { ctx.r3.u64=87; return; }
    checked(size,4); checked(output,4);
    if (!profile_for(user) || (xuid && xuid!=local_profile().xuid)) { ctx.r3.u64=0x525; return; }
    auto& service=achievement_service();
    std::lock_guard lock(service.mutex);
    if (!achievements_ready(service)) { ctx.r3.u64=0x525; return; }
    if (title && title!=0xffffffffu && title!=service.table->title_id) { ctx.r3.u64=87; return; }
    ach::AchievementEnumeration enumeration(*service.table,service.store->snapshot(),ach::language_english,flags,first,count);
    const uint32_t bytes=enumeration.buffer_size();
    uint32_t handle=0;
    const auto result=ach::register_enumerator(std::move(enumeration),handle);
    if (!result) { store(size,bytes,4); store(output,handle,4); }
    ctx.r3.u64=result;
}
static void local_profile_settings(PPCContext& ctx) {
    checked(ctx.r1.u32,88);
    const uint32_t user=ctx.r4.u32,users=ctx.r5.u32 ? ctx.r5.u32 : 1,xuids=ctx.r6.u32;
    const uint32_t count=ctx.r7.u32,ids=ctx.r8.u32,size=ctx.r9.u32,buffer=ctx.r10.u32;
    if (users>UINT32_MAX/8 || count>UINT32_MAX/4 || uint64_t(users)*count>(UINT32_MAX-8)/40)
        throw std::runtime_error("profile settings count overflow");
    if (count) checked(ids,count*4); if (ctx.r5.u32) checked(xuids,users*8);
    uint64_t needed=8+uint64_t(users)*count*40;
    std::vector<uint32_t> settings(count);
    for (uint32_t i=0;i<count;++i) {
        const auto id=uint32_t(load(ids+i*4,4)); settings[i]=id;
        if ((id>>28)==4 || (id>>28)==6) needed+=uint64_t((id>>16)&0xfff)*users;
    }
    if (needed>UINT32_MAX) throw std::runtime_error("profile settings size overflow");
    if (size) {
        checked(size,4);
        if (!buffer || load(size,4)<needed) { store(size,needed,4); ctx.r3.u64=122; return; }
    }
    const auto overlapped=uint32_t(load(ctx.r1.u32+84,4)); auto event=overlapped_event(overlapped);
    uint32_t result=0;
    if (!ctx.r5.u32 && !profile_for(user)) result=0x65b;
    else {
        checked(buffer,uint32_t(needed));
        std::vector<uint64_t> owners;
        if (ctx.r5.u32) for (uint32_t i=0;i<users;++i) owners.push_back(load(xuids+i*8,8));
        const std::vector<uint8_t> defaults(size_t(needed),0);
        guest_thread->memory->write(buffer,defaults.data(),needed);
        store(buffer,count*users,4); store(buffer+4,buffer+8,4);
        uint32_t payload=buffer+8+count*users*40;
        for (uint32_t u=0;u<users;++u) for (uint32_t k=0;k<count;++k) {
            const auto at=buffer+8+(u*count+k)*40,id=settings[k],type=id>>28;
            store(at,1,4); store(at+8,ctx.r5.u32 ? owners[u] : user,ctx.r5.u32 ? 8 : 4);
            store(at+16,id,4); store(at+24,type,1);
            if (id==0x10040002) store(at+32,unlocked_gamerscore(),4);  // XPROFILE_GAMERCARD_CRED
            if (type==4 || type==6) { const auto length=(id>>16)&0xfff; store(at+32,length,4); store(at+36,payload,4); payload+=length; }
        }
    }
    ctx.r3.u64=complete_overlapped(overlapped,result,event);
}
void user_profile_settings(PPCContext& ctx) {
    if (local_profile().enabled) { local_profile_settings(ctx); return; }
    if (ctx.r5.u32) throw std::runtime_error("remote XUID profile settings are outside the signed-out route");
    checked(ctx.r1.u32,88);
    const uint32_t count=ctx.r7.u32,ids=ctx.r8.u32,size=ctx.r9.u32,buffer=ctx.r10.u32;
    if (count>(UINT32_MAX-8)/40) throw std::runtime_error("profile setting count overflow");
    if (count) checked(ids,count*4);
    uint64_t needed=8+uint64_t(count)*40;
    for (uint32_t i=0;i<count;++i) {
        const uint32_t id=uint32_t(load(ids+i*4,4));
        if ((id>>28)==4 || (id>>28)==6) needed+=(id>>16)&0xfff;
    }
    if (needed>UINT32_MAX) throw std::runtime_error("profile setting size overflow");
    if (size) {
        checked(size,4);
        if (!buffer || load(size,4)<needed) { store(size,needed,4); ctx.r3.u64=122; return; }
    }
    const uint32_t overlapped=uint32_t(load(ctx.r1.u32+84,4));
    auto event=overlapped_event(overlapped);
    ctx.r3.u64=complete_overlapped(overlapped,0x65b,event);
}
static ContentFiles& content_storage() {
    if (!guest_thread->files) throw std::runtime_error("content storage requires an asset session");
    return guest_thread->files->content();
}
static bool content_owner(uint32_t user,uint64_t& owner) {
    if (user==0xfe || user==0xff) { owner=0; return true; }
    if (!profile_for(user)) return false;
    owner=local_profile().xuid; return true;
}
void content_create(PPCContext& ctx) {
    if (local_profile().enabled) {
        checked(ctx.r1.u32,88);
        const auto overlapped=uint32_t(load(ctx.r1.u32+84,4)); auto event=overlapped_event(overlapped);
        uint64_t owner=0;
        const auto result=content_owner(ctx.r3.u32,owner) ? content_storage().create(owner,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32) : 0x525;
        ctx.r3.u64=complete_overlapped(overlapped,result,event); return;
    }
    if (ctx.r3.u32==0xff || ctx.r3.u32==0xfe)
        throw std::runtime_error("device-owned content requires a storage design; no signed-out save backend");
    checked(ctx.r1.u32,88);
    const uint32_t overlapped=uint32_t(load(ctx.r1.u32+84,4));
    auto event=overlapped_event(overlapped);
    ctx.r3.u64=complete_overlapped(overlapped,0x525,event);
}
void content_creator(PPCContext& ctx) {
    if (local_profile().enabled) {
        const auto overlapped=ctx.r7.u32; auto event=overlapped_event(overlapped); uint64_t owner=0;
        const auto result=content_owner(ctx.r3.u32,owner) ? content_storage().creator(owner,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32) : 0x525;
        ctx.r3.u64=complete_overlapped(overlapped,result,event); return;
    }
    if (ctx.r3.u32==0xff || ctx.r3.u32==0xfe)
        throw std::runtime_error("device-owned content requires a storage design; no signed-out save backend");
    const uint32_t overlapped=ctx.r7.u32;
    auto event=overlapped_event(overlapped);
    ctx.r3.u64=complete_overlapped(overlapped,0x525,event);
}
void content_close(PPCContext& ctx) {
    if (local_profile().enabled) {
        const auto overlapped=ctx.r4.u32; auto event=overlapped_event(overlapped);
        const auto result=content_storage().unmount(ctx.r3.u32);
        ctx.r3.u64=complete_overlapped(overlapped,result,event); return;
    }
    const uint32_t root=ctx.r3.u32,overlapped=ctx.r4.u32;
    unsigned length=0;
    for (;length<16;++length) {
        if (uint64_t(root)+length>=GuestMemory::size) throw std::runtime_error("invalid content root");
        checked(root+length,1); if (!load(root+length,1)) break;
    }
    if (!length || length==16) throw std::runtime_error("content root must contain 1..15 characters");
    auto event=overlapped_event(overlapped);
    ctx.r3.u64=complete_overlapped(overlapped,2,event); // No mounts in the signed-out profile.
}
void content_device_state(PPCContext& ctx) {
    const uint32_t result=ctx.r3.u32==1 ? 0 : 0x48f,overlapped=ctx.r4.u32;
    auto event=overlapped_event(overlapped);
    ctx.r3.u64=complete_overlapped(overlapped,result,event);
}
void content_device_data(PPCContext& ctx) { ctx.r3.u64=content_storage().device_data(ctx.r3.u32,ctx.r4.u32); }
void content_enumerator(PPCContext& ctx) {
    uint64_t owner=0;
    ctx.r3.u64=content_owner(ctx.r3.u32,owner) ? content_storage().create_enumerator(owner,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32) : 0x525;
}
void content_device_enumerator(PPCContext& ctx) {
    ctx.r3.u64=content_storage().create_device_enumerator(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32);
}
void content_enumerate(PPCContext& ctx) {
    if (ctx.r4.u32) { ctx.r3.u64=87; return; }
    const auto overlapped=ctx.r8.u32; auto event=overlapped_event(overlapped);
    uint32_t count=0;
    if (ach::is_enumerator_handle(ctx.r3.u32)) {
        const uint32_t buffer=ctx.r5.u32,bytes=ctx.r6.u32,items=ctx.r7.u32;
        if (items) checked(items,4);
        std::vector<uint8_t> out(bytes);
        if (bytes) checked(buffer,bytes);
        uint32_t written=0; size_t used=0;
        const auto result=ach::enumerate(ctx.r3.u32,buffer,out.data(),bytes,written,used);
        if (used) guest_thread->memory->write(buffer,out.data(),used);
        if (items) store(items,written,4);
        ctx.r3.u64=complete_overlapped(overlapped,result,event,written);
        return;
    }
    const auto result=content_storage().enumerate(ctx.r3.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,count);
    ctx.r3.u64=complete_overlapped(overlapped,result,event,count);
}
static std::string sync_name(uint32_t output, uint32_t attributes) {
    if (output%4) throw std::runtime_error("unaligned synchronization output");
    checked(output,4);
    if (!attributes) return {};
    checked(attributes,12);
    if (attributes%4 || load(attributes,4)!=0xfffffffc || load(attributes+8,4)!=0x80)
        throw std::runtime_error("unsupported synchronization object attributes");
    const uint32_t descriptor=uint32_t(load(attributes+4,4)); checked(descriptor,8);
    const uint32_t length=uint32_t(load(descriptor,2)), buffer=uint32_t(load(descriptor+4,4));
    if (descriptor%4 || !length || length>load(descriptor+2,2)) throw std::runtime_error("invalid synchronization name");
    checked(buffer,length);
    std::string name(length,'\0'); guest_thread->memory->read(buffer,name.data(),length);
    for (auto c:name) if (c<32 || c>126 || c=='/' || c=='\\') throw std::runtime_error("invalid synchronization name character");
    return name;
}
static void create_sync(PPCContext& ctx, bool semaphore) {
    const uint32_t output=ctx.r3.u32;
    const auto name=sync_name(output,ctx.r4.u32);
    if (!semaphore && ctx.r5.u32>1) throw std::runtime_error("invalid event type");
    std::lock_guard lock(events_mutex);
    const auto kind=semaphore ? NativeEvent::semaphore : NativeEvent::event;
    if (!name.empty()) for (const auto& [handle,event]:events) {
        if (_stricmp(name.c_str(),event->name.c_str())) continue;
        if (name!=event->name || event->kind!=kind) throw std::runtime_error("conflicting named synchronization object");
        if (event->opens==UINT_MAX) throw std::runtime_error("synchronization reference overflow");
        store(output,handle,4); ++event->opens; ctx.r3.u64=0x40000000; return;
    }
    if (semaphore && (ctx.r5.s32<0 || ctx.r6.s32<=0 || ctx.r5.s32>ctx.r6.s32)) {
        store(output,0,4); ctx.r3.u64=0xc000000d; return;
    }
    if (next_event>=0x74000000) throw std::runtime_error("synchronization handle capacity exhausted");
    auto event=std::make_shared<NativeEvent>(); event->kind=kind; event->name=name;
    event->native=semaphore ? CreateSemaphoreW(nullptr,ctx.r5.s32,ctx.r6.s32,nullptr)
        : CreateEventW(nullptr,ctx.r5.u32==0,ctx.r6.u32!=0,nullptr);
    if (!event->native) throw std::runtime_error("native synchronization creation failed");
    const auto handle=next_event; next_event+=4;
    events.emplace(handle,std::move(event)); store(output,handle,4); ctx.r3.u64=0;
}
void event_create(PPCContext& ctx) { create_sync(ctx,false); }
void semaphore_create(PPCContext& ctx) { create_sync(ctx,true); }
// Upstream native_sync_objects.cpp:402; NT argument positions from sub_824D0A28 and its callers.
void semaphore_release(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("semaphore release during a live reservation");
    if (ctx.r4.s32<=0) { ctx.r3.u64=0xc000000d; return; }
    const auto event=event_at(ctx.r3.u32);
    if (!event) { ctx.r3.u64=0xc0000008; return; }
    if (event->kind!=NativeEvent::semaphore) { ctx.r3.u64=0xc0000024; return; }
    if (ctx.r5.u32) checked(ctx.r5.u32,4);
    LONG previous=0;
    if (!ReleaseSemaphore(event->native,ctx.r4.s32,&previous)) {
        if (GetLastError()!=ERROR_TOO_MANY_POSTS) throw std::runtime_error("native semaphore release failed");
        ctx.r3.u64=0xc0000047; return;
    }
    if (ctx.r5.u32) store(ctx.r5.u32,uint32_t(previous),4);
    ctx.r3.u64=0;
}
void event_clear(PPCContext& ctx) {
    const auto event=event_at(ctx.r3.u32);
    if (!event) { ctx.r3.u64=0xc0000008; return; }
    if (event->kind!=NativeEvent::event) { ctx.r3.u64=0xc0000024; return; }
    if (!ResetEvent(event->native)) throw std::runtime_error("native event reset failed");
    ctx.r3.u64=0;
}
static uint64_t wait_milliseconds(uint32_t timeout) {
    if (!timeout) return 0;
    checked(timeout,8);
    const uint64_t bits=load(timeout,8);
    uint64_t ticks;
    if (bits>>63) ticks=uint64_t(0)-bits;
    else { const auto now=guest_system_time(); ticks=bits>now ? bits-now : 0; }
    return ticks/10000+(ticks%10000!=0);
}
static uint32_t wait_native_single(HANDLE native,uint32_t timeout,bool alertable) {
    const bool infinite=timeout==0;
    uint64_t remaining=wait_milliseconds(timeout);
    for (;;) {
        const DWORD milliseconds=infinite ? INFINITE : DWORD(std::min<uint64_t>(remaining,INFINITE-1));
        const DWORD result=WaitForSingleObjectEx(native,milliseconds,alertable);
        if (result==WAIT_TIMEOUT && !infinite && remaining>milliseconds) { remaining-=milliseconds; continue; }
        if (result==WAIT_OBJECT_0) return 0;
        if (result==WAIT_TIMEOUT) return 0x102;
        if (result==WAIT_IO_COMPLETION) return 0xc0;
        throw std::runtime_error("native single-object wait failed");
    }
}
void wait_single(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("wait during a live guest reservation");
    if (ctx.r4.u32>1 || ctx.r5.u32>1) throw std::runtime_error("unsupported wait mode/alertable value");
    const auto event=event_at(ctx.r3.u32);
    const auto thread=event ? std::shared_ptr<void>{} : retain_native_thread(ctx.r3.u32);
    const HANDLE native=event ? event->native : thread.get();
    if (!native) { ctx.r3.u64=0xc0000008; return; }
    ctx.r3.u64=wait_native_single(native,ctx.r6.u32,ctx.r5.u32!=0);
}
void wait_multiple(PPCContext& ctx) {
    const uint32_t count=ctx.r3.u32,handles=ctx.r4.u32,type=ctx.r5.u32,timeout=ctx.r8.u32;
    if (guest_thread->reservation.valid || !count || count>64 || type>1 || ctx.r6.u32>1 || ctx.r7.u32>1)
        throw std::runtime_error("unsupported native multiple-wait profile");
    checked(handles,count*4);
    std::array<uint32_t,64> values{};
    std::array<std::shared_ptr<NativeEvent>,64> retained{};
    std::array<std::shared_ptr<void>,64> retained_threads{};
    std::array<HANDLE,64> native{};
    for (uint32_t i=0;i<count;++i) {
        values[i]=uint32_t(load(handles+i*4,4));
        if (std::find(values.begin(),values.begin()+i,values[i])!=values.begin()+i)
            throw std::runtime_error("duplicate native multiple-wait handle");
        retained[i]=event_at(values[i]);
        native[i]=retained[i] ? retained[i]->native : nullptr;
        if (!native[i]) { retained_threads[i]=retain_native_thread(values[i]); native[i]=retained_threads[i].get(); }
        if (!native[i]) { ctx.r3.u64=0xc0000008; return; }
    }
    uint64_t remaining=wait_milliseconds(timeout);
    for (;;) {
        const DWORD milliseconds=timeout ? DWORD(std::min<uint64_t>(remaining,INFINITE-1)) : INFINITE;
        const DWORD result=WaitForMultipleObjectsEx(count,native.data(),type==0,milliseconds,ctx.r7.u32!=0);
        if (result==WAIT_TIMEOUT && timeout && remaining>milliseconds) { remaining-=milliseconds; continue; }
        if (result<count || (result>=WAIT_ABANDONED_0 && result<WAIT_ABANDONED_0+count) ||
            result==WAIT_TIMEOUT || result==WAIT_IO_COMPLETION) { ctx.r3.u64=result; return; }
        throw std::runtime_error("native multiple-object wait failed");
    }
}
// Dispatcher headers may be initialized inline by the original guest.
static std::mutex dispatcher_mutex;
static std::unordered_map<uint32_t,uint32_t> dispatchers;
static uint32_t dispatcher_handle(uint32_t object) {
    std::lock_guard lock(dispatcher_mutex);
    if (!object || object%4) throw std::runtime_error("invalid kernel dispatcher pointer");
    checked(object,20);
    if (const auto found=dispatchers.find(object);found!=dispatchers.end()) return found->second;
    const uint32_t type=uint32_t(load(object,1));
    const int32_t state=int32_t(load(object+4,4));
    auto event=std::make_shared<NativeEvent>();
    if (type==0 || type==1) {
        event->kind=NativeEvent::event;
        event->native=CreateEventW(nullptr,type==0,state!=0,nullptr);
    } else if (type==5) {
        const int32_t maximum=int32_t(load(object+16,4));
        if (state<0 || maximum<=0 || state>maximum) throw std::runtime_error("invalid kernel semaphore counts");
        event->kind=NativeEvent::semaphore;
        event->native=CreateSemaphoreW(nullptr,state,maximum,nullptr);
    } else throw std::runtime_error("unsupported kernel dispatcher type: "+std::to_string(type));
    if (!event->native) throw std::runtime_error("native kernel dispatcher creation failed");
    std::lock_guard registry_lock(events_mutex);
    if (next_event>=0x74000000) throw std::runtime_error("dispatcher handle capacity exhausted");
    const uint32_t handle=next_event; next_event+=4;
    events.emplace(handle,std::move(event)); dispatchers.emplace(object,handle);
    std::fprintf(stderr,"BOOT dispatcher object=0x%08X type=%u initial=%d\n",object,type,state);
    return handle;
}
void kernel_wait(PPCContext& ctx) {
    const uint32_t object=ctx.r3.u32;
    const auto thread=retain_native_thread(object,true);
    if (thread) {
        if (guest_thread->reservation.valid) throw std::runtime_error("wait during a live guest reservation");
        if (ctx.r5.u32>1 || ctx.r6.u32>1) throw std::runtime_error("unsupported wait mode/alertable value");
        ctx.r3.u64=wait_native_single(thread.get(),ctx.r7.u32,ctx.r6.u32!=0);
        return;
    }
    PPCContext wait{};
    wait.r3.u64=dispatcher_handle(object); wait.r4.u64=ctx.r5.u32;
    wait.r5.u64=ctx.r6.u32; wait.r6.u64=ctx.r7.u32;
    wait_single(wait);
    if (!wait.r3.u32 && load(object,1)==1) {
        std::lock_guard lock(dispatcher_mutex);
        store(object+4,0,4);
    }
    ctx.r3.u64=wait.r3.u64;
}
void kernel_event_set(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("kernel event set during a live reservation");
    const uint32_t object=ctx.r3.u32,handle=dispatcher_handle(object);
    std::lock_guard lock(dispatcher_mutex);
    const uint32_t previous=uint32_t(load(object+4,4));
    if (signal(handle)) throw std::runtime_error("kernel set on a non-event dispatcher");
    store(object+4,1,4); ctx.r3.u64=previous;
}
void kernel_event_reset(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("kernel event reset during a live reservation");
    const uint32_t object=ctx.r3.u32,handle=dispatcher_handle(object);
    std::lock_guard lock(dispatcher_mutex);
    const auto event=event_at(handle);
    if (!event || event->kind!=NativeEvent::event) throw std::runtime_error("kernel reset on a non-event dispatcher");
    const uint32_t previous=uint32_t(load(object+4,4));
    if (!ResetEvent(event->native)) throw std::runtime_error("native kernel event reset failed");
    store(object+4,0,4); ctx.r3.u64=previous;
}
void kernel_wait_multiple(PPCContext& ctx) {
    const uint32_t count=ctx.r3.u32,objects=ctx.r4.u32,type=ctx.r5.u32,timeout=ctx.r9.u32;
    if (guest_thread->reservation.valid || !count || count>32 || type>1 || ctx.r7.u32>1 || ctx.r8.u32)
        throw std::runtime_error("unsupported kernel multiple-wait profile");
    checked(objects,count*4);
    uint64_t remaining=0;
    if (timeout) {
        checked(timeout,8); const uint64_t bits=load(timeout,8);
        if (bits && !(bits>>63)) throw std::runtime_error("absolute kernel multiple wait is unsupported");
        const uint64_t ticks=uint64_t(0)-bits;
        remaining=ticks/10000+(ticks%10000!=0);
    }
    std::array<uint32_t,32> addresses{};
    std::array<std::shared_ptr<NativeEvent>,32> retained{};
    std::array<std::shared_ptr<void>,32> retained_threads{};
    std::array<HANDLE,32> native{};
    for (uint32_t i=0;i<count;++i) {
        addresses[i]=uint32_t(load(objects+i*4,4));
        if (std::find(addresses.begin(),addresses.begin()+i,addresses[i])!=addresses.begin()+i)
            throw std::runtime_error("duplicate kernel multiple-wait object");
        retained_threads[i]=retain_native_thread(addresses[i],true);
        if (retained_threads[i]) native[i]=retained_threads[i].get();
        else {
            retained[i]=event_at(dispatcher_handle(addresses[i]));
            if (!retained[i]) throw std::runtime_error("kernel wait object was closed");
            native[i]=retained[i]->native;
        }
    }
    for (;;) {
        const DWORD milliseconds=timeout ? DWORD(std::min<uint64_t>(remaining,INFINITE-1)) : INFINITE;
        const DWORD result=WaitForMultipleObjectsEx(count,native.data(),type==0,milliseconds,FALSE);
        if (result==WAIT_TIMEOUT && timeout && remaining>milliseconds) { remaining-=milliseconds; continue; }
        if (result==WAIT_TIMEOUT) { ctx.r3.u64=0x102; return; }
        if (result>=WAIT_OBJECT_0+count) throw std::runtime_error("native kernel multiple wait failed");
        std::lock_guard lock(dispatcher_mutex);
        for (uint32_t i=0;i<count;++i)
            if ((type==0 || result==i) && load(addresses[i],1)==1) store(addresses[i]+4,0,4);
        ctx.r3.u64=result; return;
    }
}
void notification_position(PPCContext& ctx) {
    const auto flags=ctx.r3.u32;
    if ((flags&~0xfu) || (flags&3)==3 || (flags&12)==12) throw std::runtime_error("unsupported notification placement");
    placement.store(ctx.r3.u32,std::memory_order_relaxed);
}
void user_signin(PPCContext& ctx) { ctx.r3.u64=profile_for(ctx.r3.u32) ? 1 : 0; }
void user_name(PPCContext& ctx) {
    if (!profile_for(ctx.r3.u32)) { ctx.r3.u64=0x525; return; }
    const auto size=ctx.r5.u32,output=ctx.r4.u32;
    if (!size) { ctx.r3.u64=87; return; }
    checked(output,size); const auto& name=local_profile().name;
    const auto length=std::min<size_t>(name.size(),size-1);
    guest_thread->memory->write(output,name.data(),length); store(output+uint32_t(length),0,1); ctx.r3.u64=0;
}
// NativeInput::current/get_state: user zero remains connected at rest, others are absent.
void input_state(PPCContext& ctx) {
    const uint32_t user=ctx.r3.u32,output=ctx.r5.u32;
    if (user>3 || (ctx.r4.u32&~1u) || !output) throw std::runtime_error("unsupported XamInputGetState request");
    if (const auto* script=input_script()) {
        const auto snapshot=script->poll(user);
        if (!snapshot.state.connected) { ctx.r3.u64=0x48f; return; }
        checked(output,16);
        const auto& p=snapshot.state;
        store(output,snapshot.packet,4); store(output+4,p.buttons,2);
        store(output+6,p.lt,1); store(output+7,p.rt,1);
        store(output+8,uint16_t(p.lx),2); store(output+10,uint16_t(p.ly),2);
        store(output+12,uint16_t(p.rx),2); store(output+14,uint16_t(p.ry),2);
        ctx.r3.u64=0; return;
    }
    if (user) { ctx.r3.u64=0x48f; return; }
    checked(output,16);
    const uint8_t state[16]{};
    guest_thread->memory->write(output,state,sizeof(state));
    ctx.r3.u64=0;
}
void input_vibration(PPCContext& ctx) {
    const uint32_t user=ctx.r3.u32;
    if (user>3 || ctx.r4.u32) throw std::runtime_error("unsupported XamInputSetState request");
    checked(ctx.r5.u32,4);
    ctx.r3.u64=input_script() ? (input_script()->poll(user).state.connected ? 0 : 0x48f) : (user ? 0x48f : 0);
}
void system_version(PPCContext& ctx) { ctx.r3.u64=0x20308000; }
void game_region(PPCContext& ctx) { ctx.r3.u64=0xff; }
void nui_status(PPCContext& ctx) {
    checked(ctx.r3.u32,24);
    for (unsigned i=0;i<6;++i) store(ctx.r3.u32+i*4,0,4);
    // Upstream nui_device_status.h: connected + ready at ABI offset 12.
    if (input_script()) store(ctx.r3.u32+12,3,4);
}
void xconfig(PPCContext& ctx) {
    const auto category=uint16_t(ctx.r3.u32), setting=uint16_t(ctx.r4.u32);
    const uint32_t output=ctx.r5.u32, capacity=uint16_t(ctx.r6.u32), required=ctx.r7.u32;
    if (category!=3 || (setting!=9 && setting!=14)) throw std::runtime_error("unsupported XConfig query: "+std::to_string(category)+","+std::to_string(setting));
    const uint32_t size=setting==9 ? 4 : 1;
    uint32_t status=0;
    if (output && capacity<size) status=0xc0000023;
    else if (!output && capacity) status=0xc00000f1;
    if (!status && output) checked(output,size);
    if (required) checked(required,2);
    if (!status && output) store(output,setting==9 ? console_language : 103,size); // English / US reference profile.
    if (required) store(required,status ? 0 : size,2);
    ctx.r3.u64=status;
}
void multibyte_unicode(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32, capacity=ctx.r4.u32, written=ctx.r5.u32, input=ctx.r6.u32;
    const uint32_t units=std::min(ctx.r7.u32,capacity/2), bytes=units*2;
    if (units>1024*1024) throw std::runtime_error("multibyte conversion too large");
    if (units) { checked(input,units); checked(output,bytes); }
    if (written) checked(written,4);
    if (overlaps(output,bytes,input,units) || (written &&
        (overlaps(output,bytes,written,4) || overlaps(input,units,written,4))))
        throw std::runtime_error("multibyte conversion buffers overlap");
    std::vector<uint8_t> source(units);
    guest_thread->memory->read(input,source.data(),units);
    for (auto c:source) if (c>=128) throw std::runtime_error("Xbox multibyte encoding outside ASCII is unknown");
    for (uint32_t i=0;i<units;++i) store(output+i*2,source[i],2);
    if (written) store(written,bytes,4);
    ctx.r3.u64=0;
}
void message_in_process(PPCContext& ctx) {
    // XMPGetPlaybackController: the title owns playback, with no dashboard lock.
    if (ctx.r3.u32!=0xfa || ctx.r4.u32!=0x7001b) throw std::runtime_error("unsupported XAM in-process message");
    checked(ctx.r5.u32,12);
    const uint32_t controller=uint32_t(load(ctx.r5.u32+4,4)),locked=uint32_t(load(ctx.r5.u32+8,4));
    checked(controller,4); checked(locked,4);
    store(controller,0,4); store(locked,0,4); ctx.r3.u64=0;
}
void message_start(PPCContext& ctx) {
    // XUserAwardAvatarAssets: no Avatar inventory backend; match upstream's diagnostic completion.
    if (ctx.r3.u32==0xfb && ctx.r4.u32==0xb0071) {
        uint32_t count=0,array=0;
        if (ctx.r6.u32 && ctx.r7.u32>=8 && guest_thread->memory->is_committed(ctx.r6.u32,8)) {
            count=uint32_t(load(ctx.r6.u32,4)); array=uint32_t(load(ctx.r6.u32+4,4));
        }
        std::fprintf(stderr,"PROFILE avatar awards count=%u backend=none\n",count);
        for (uint32_t i=0;array && i<std::min<uint32_t>(count,64);++i) {
            const uint64_t at=uint64_t(array)+i*8;
            if (at+8>GuestMemory::size || !guest_thread->memory->is_committed(uint32_t(at),8)) break;
            std::fprintf(stderr,"PROFILE avatar award user=%u id=%u backend=none\n",
                uint32_t(load(uint32_t(at),4)),uint32_t(load(uint32_t(at)+4,4)));
        }
        ctx.r3.u64=complete_overlapped(ctx.r5.u32,0);
        return;
    }
    // 0xB0008 is XUserWriteAchievements, sent after a race once a profile is signed in; with no Live it just completes.
    if (ctx.r3.u32!=0xfb || (ctx.r4.u32!=0xb0006 && ctx.r4.u32!=0xb0007 && ctx.r4.u32!=0xb0008))
        throw std::runtime_error("unsupported XAM message: "+std::to_string(ctx.r4.u32));
    if (ctx.r4.u32==0xb0008) {
        uint32_t count=0,array=0;
        if (ctx.r6.u32 && ctx.r7.u32>=8) { checked(ctx.r6.u32,8); count=uint32_t(load(ctx.r6.u32,4)); array=uint32_t(load(ctx.r6.u32+4,4)); }
        std::fprintf(stderr,"PROFILE achievements count=%u backend=%s\n",count,local_profile().enabled ? "local-store" : "no-live");
        record_achievements(count,array);
    }
    if (ctx.r7.u32) checked(ctx.r6.u32,ctx.r7.u32);
    const auto overlapped=ctx.r5.u32;
    if (overlapped) {
        checked(overlapped,0x1c);
        if (load(overlapped+0x10,4)) throw std::runtime_error("XAM completion routine is not implemented");
        const uint32_t event=uint32_t(load(overlapped+0xc,4));
        if (event && !event_at(event)) throw std::runtime_error("invalid XAM completion event");
        store(overlapped,0,4); store(overlapped+4,0,4); store(overlapped+0x18,0,4);
        if (event) signal(event);
    }
    const uint32_t thread=guest_thread->thread_object;
    if (thread && uint64_t(thread)+356<=GuestMemory::size && guest_thread->memory->is_committed(thread+352,4)) store(thread+352,0,4);
    ctx.r3.u64=overlapped ? 997 : 0;
}
void message_start_extended(PPCContext& ctx) {
    if (ctx.r3.u32==0xfb && ctx.r4.u32==0xb0071) { message_start(ctx); return; }
    // The synchronous XMPSetPlaybackController retains title playback control.
    if (ctx.r3.u32!=0xfa || ctx.r4.u32!=0x7001a || ctx.r5.u32 || ctx.r7.u32!=12)
        throw std::runtime_error("unsupported extended XAM message");
    checked(ctx.r6.u32,12); ctx.r3.u64=0;
}
struct Winsock {
    unsigned acquisitions=0;
    std::mutex mutex;
    ~Winsock() { while (acquisitions) { if (WSACleanup()) std::terminate(); --acquisitions; } }
};
static Winsock winsock;
void winsock_startup(PPCContext& ctx) {
    const uint32_t output=ctx.r5.u32;
    if (ctx.r3.u32!=1) throw std::runtime_error("unsupported Winsock caller");
    checked(output,400);
    std::lock_guard lock(winsock.mutex);
    if (winsock.acquisitions==UINT_MAX) throw std::runtime_error("Winsock acquisition count overflow");
    WSADATA native{};
    const auto result=WSAStartup(uint16_t(ctx.r4.u32),&native);
    if (result) { ctx.r3.u64=uint32_t(result); return; }
    if (LOBYTE(native.wVersion)<2) { if (WSACleanup()) std::terminate(); throw std::runtime_error("legacy Winsock profile is unsupported"); }
    ++winsock.acquisitions;
    std::array<uint8_t,400> data{};
    const auto word=[&](unsigned at,uint16_t value) { data[at]=uint8_t(value>>8); data[at+1]=uint8_t(value); };
    word(0,native.wVersion); word(2,native.wHighVersion);
    std::memcpy(data.data()+4,native.szDescription,257);
    std::memcpy(data.data()+261,native.szSystemStatus,129);
    word(390,native.iMaxSockets); word(392,native.iMaxUdpDg);
    try { guest_thread->memory->write(output,data.data(),data.size()); }
    catch (...) { if (WSACleanup()) std::terminate(); --winsock.acquisitions; throw; }
    ctx.r3.u64=0;
}
}

// Explicit diagnostic policy from upstream fcf9b77 game_patches.cpp (GPL-3.0).
PPC_FUNC(sub_82817B48) {
    static const bool finish=[] {
        const char* value=std::getenv("CORE_MOVIE_FINISHED");
        return value && std::string_view(value)=="1";
    }();
    using clock=std::chrono::steady_clock;
    struct Player { core::MovieFinishProgress progress; clock::time_point first=clock::now(); bool logged=false; };
    static std::mutex mutex;
    // shortcut: player addresses are tracked for this boot; reset on destruction before supporting pointer reuse across movies.
    static std::unordered_map<uint32_t,Player> players;
    const uint32_t player=ctx.r3.u32;
    if (finish) {
        std::lock_guard lock(mutex);
        auto& entry=players[player];
        const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(clock::now()-entry.first).count();
        if (entry.progress.ready(uint64_t(elapsed))) {
            if (!entry.logged) std::fprintf(stderr,"MOVIE_FINISHED explicit=1 player=0x%08X successful=%u elapsed_ms=%llu result=0x16660026\n",
                player,entry.progress.successful,static_cast<unsigned long long>(elapsed));
            entry.logged=true;
            ctx.r3.u64=0x16660026;
            return;
        }
    }
    // MOVIE1: the caller passes flag bit 0 ("return at once when no decoded frame is queued"). The game then
    // skips the movie draw for that frame and the presented frame is black (every other frame when the loop
    // runs faster than the 29.97 fps video). Without the bit the player waits for decoder readiness, so every
    // presented frame carries a movie frame (upstream game_patches.cpp semantics). CORE_MOVIE_NONBLOCKING=1
    // keeps the original flag for diagnosis. BOOT2 can hook skip input here as well.
    static const bool nonblocking=[] {
        const char* value=std::getenv("CORE_MOVIE_NONBLOCKING");
        return value && std::string_view(value)=="1";
    }();
    if (!nonblocking) ctx.r4.u64&=~uint64_t(1);
    // BOOT2: RenderNextFrame runs every frame while a movie plays. The skip hold (input_script.cpp masks the skip
    // buttons in the live pad) is active only while these calls continue, so it never outlasts the movie. The
    // game's own skip path (8243AA44 -> sub_82817C40, ending with 0x16660026) is untouched: it just sees no press.
    core::boot2::movie_gate().movie_call(core::boot2::seconds_now());
    // Preserve the original thunk's argument registers, r10 target and tail LR.
    ctx.r10.u64=core::load(uint32_t(core::load(player,4))+80,4);
    core::call_indirect(ctx,base,ctx.r10.u32);
#ifdef CORE_IMPORT_METRICS
    if (!finish && ctx.r3.u32==0x16660026) {
        std::lock_guard lock(mutex);
        auto& entry=players[player];
        if (!entry.logged) {
            std::fprintf(stderr,"MOVIE_NATURAL_EOF player=0x%08X wall_s=%.9f\n",player,double(core::time_base())/49875000);
            entry.logged=true;
            core::report_audio();
        }
    }
#endif
    if (finish) {
        std::lock_guard lock(mutex);
        players[player].progress.observe(ctx.r3.u32);
    }
}
