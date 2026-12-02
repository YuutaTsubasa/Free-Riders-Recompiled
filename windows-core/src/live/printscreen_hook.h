// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <future>
#include <thread>

namespace core::live::screenshot {
constexpr bool hook_wanted(bool focused,uint32_t key,bool closing) {return focused && key==VK_SNAPSHOT && !closing;}
struct HookEvent {bool swallow=false,request=false;};
constexpr HookEvent hook_event(int code,uint32_t key,uint32_t message,bool focused) {
    const bool swallow=code==HC_ACTION && key==VK_SNAPSHOT && focused &&
        (message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_KEYUP || message==WM_SYSKEYUP);
    return {swallow,swallow && (message==WM_KEYUP || message==WM_SYSKEYUP)};
}
// WH_KEYBOARD_LL is dispatched on its installing thread; keep that message loop independent of rendering.
class PrintScreenHook {
    std::thread thread_;
    std::atomic<HWND> window_{nullptr};
    std::atomic<bool> pending_{false},installed_{false},down_{false},opened_{false};
    std::atomic<DWORD> down_ms_{0}; // when the press under way began (the key's own time)
    DWORD thread_id_=0;
    inline static thread_local PrintScreenHook* owner_=nullptr;
    static LRESULT CALLBACK callback(int code,WPARAM message,LPARAM data) {
        if(code==HC_ACTION && owner_) {
            const auto window=owner_->window_.load();
            const auto event=hook_event(code,reinterpret_cast<const KBDLLHOOKSTRUCT*>(data)->vkCode,
                uint32_t(message),window && GetForegroundWindow()==window);
            // Held for long_press_ms the press opens the screenshots folder at once (take_long_press, polled by the
            // window), and its release takes no screenshot (the user, 2026-11-28). Repeats while held are no new press.
            const auto* key=reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            if(event.swallow && (message==WM_KEYDOWN || message==WM_SYSKEYDOWN) && !owner_->down_.load())
                {owner_->down_ms_=key->time;owner_->opened_=false;owner_->down_=true;}
            if(event.request) {
                owner_->down_=false;
                if(!owner_->opened_.exchange(false))owner_->pending_.store(true,std::memory_order_relaxed);
            }
            if(event.swallow)return 1;
        }
        return CallNextHookEx(nullptr,code,message,data);
    }
public:
    ~PrintScreenHook() {stop();}
    bool installed() const {return installed_.load();}
    bool take() {return pending_.exchange(false);}
    // True once per press, when it has been held for long_press_ms.
    bool take_long_press() {
        if(!down_.load() || opened_.load() || GetTickCount()-down_ms_.load()<long_press_ms)return false;
        return !opened_.exchange(true);
    }
    static constexpr DWORD long_press_ms=1000;
    DWORD start(HWND window) {
        if(thread_.joinable())return 0;
        window_=window;
        std::promise<DWORD> ready;auto result=ready.get_future();
        thread_=std::thread([this,window,ready=std::move(ready)]() mutable {
            owner_=this;thread_id_=GetCurrentThreadId();
            MSG message{};PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE);
            const auto hook=GetForegroundWindow()==window?SetWindowsHookExW(WH_KEYBOARD_LL,callback,GetModuleHandleW(nullptr),0):nullptr;
            const DWORD error=hook?0:GetLastError();
            installed_=hook!=nullptr;ready.set_value(hook?0:error?error:ERROR_INVALID_WINDOW_HANDLE);
            if(hook) {
                while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}
                UnhookWindowsHookEx(hook);
            }
            installed_=false;owner_=nullptr;
        });
        const auto error=result.get();
        if(error)stop();
        return error;
    }
    void stop() {
        window_=nullptr;pending_=false;
        if(thread_.joinable()){PostThreadMessageW(thread_id_,WM_QUIT,0,0);thread_.join();}
        thread_id_=0;pending_=false;
    }
};
}
