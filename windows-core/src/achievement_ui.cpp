// SPDX-License-Identifier: GPL-3.0-or-later
#include "achievement_ui.h"
#include "achievement_hooks.h"
#include "mydata_ach.h"
#include "live/device.h"
#include "live/photo_mode.h"
#include "settings.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace core::ach_ui {
namespace {
std::weak_ptr<Controller> installed;
std::string lower(std::string_view value) {
    std::string out(value);
    for (auto& c : out) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return out;
}
constexpr uint16_t button_up = 0x1, button_down = 0x2, button_start = 0x10, button_back = 0x20, button_lb = 0x100,
                   button_rb = 0x200, button_b = 0x2000;
}  // namespace

std::optional<uint32_t> parse_language(std::string_view value, uint32_t game_language) {
    const auto v = lower(value);
    if (v.empty() || v == "auto") return game_language;
    static const std::pair<const char*, uint32_t> names[] = {{"en", lang_english}, {"ja", lang_japanese}, {"de", lang_german},
        {"fr", lang_french}, {"es", lang_spanish}, {"it", lang_italian}, {"zh-tw", lang_tchinese}, {"zh", lang_tchinese}};
    for (const auto& [name, id] : names) if (v == name) return id;
    if (v.size() == 1 && v[0] >= '1' && v[0] <= '8') return uint32_t(v[0] - '0');
    return std::nullopt;
}
Config read_config(uint32_t game_language) {
    Config config;
    const auto flag = [](const char* env, const char* key, bool fallback) {
        const auto value = setting(env, key, fallback ? "1" : "0");
        if (value == "1") return true;
        if (value == "0") return false;
        std::fprintf(stderr, "ACH warning: %s / %s must be 0 or 1; using %d\n", env, key, int(fallback));
        return fallback;
    };
    config.notifications = flag("CORE_ACH_NOTIFICATIONS", "achievement_notifications", true);
    config.sound = flag("CORE_ACH_SOUND", "achievement_sound", true);
    const auto menu = lower(setting("CORE_ACH_MENU", "achievement_menu", "pause"));
    if (menu == "pause") config.menu = MenuMode::pause; // Compatibility name; opens from My Data.
    else if (menu == "hotkey") config.menu = MenuMode::hotkey;
    else if (menu == "off" || menu == "0") config.menu = MenuMode::off;
    else std::fprintf(stderr, "ACH warning: achievement_menu must be pause (My Data), hotkey or off; using pause\n");
    const auto language = setting("CORE_ACH_LANGUAGE", "achievement_language", "auto");
    if (const auto id = parse_language(language, game_language)) config.language = *id;
    else { config.language = game_language; std::fprintf(stderr, "ACH warning: unknown achievement_language; using the game language\n"); }
    return config;
}

std::span<const uint8_t> Catalog::icon(uint32_t image_id) const {
    if (xdbf.empty()) return {};
    try { return ach::Xdbf(xdbf).find(ach::xdbf_ns_image, image_id); }
    catch (const std::exception&) { return {}; }
}

const UiText& ui_text(uint32_t language) {
    // Written for this project (UTF-8). zh-TW is offered for the header strings although the XDBF has no zh table.
    static const UiText english{"Achievement Unlocked", "Achievements", "Back", "Secret achievement"};
    static const UiText japanese{"\xE5\xAE\x9F\xE7\xB8\xBE\xE3\x81\xAE\xE3\x83\xAD\xE3\x83\x83\xE3\x82\xAF\xE3\x81\x8C\xE8\xA7\xA3\xE9\x99\xA4\xE3\x81\x95\xE3\x82\x8C\xE3\x81\xBE\xE3\x81\x97\xE3\x81\x9F",
        "\xE5\xAE\x9F\xE7\xB8\xBE", "\xE6\x88\xBB\xE3\x82\x8B", "\xE3\x82\xB7\xE3\x83\xBC\xE3\x82\xAF\xE3\x83\xAC\xE3\x83\x83\xE3\x83\x88\xE5\xAE\x9F\xE7\xB8\xBE"};
    static const UiText german{"Erfolg freigeschaltet", "Erfolge", "Zur\xC3\xBC" "ck", "Geheimer Erfolg"};
    static const UiText french{"Succ\xC3\xA8s d\xC3\xA9verrouill\xC3\xA9", "Succ\xC3\xA8s", "Retour", "Succ\xC3\xA8s secret"};
    static const UiText spanish{"Logro desbloqueado", "Logros", "Atr\xC3\xA1s", "Logro secreto"};
    static const UiText italian{"Obiettivo sbloccato", "Obiettivi", "Indietro", "Obiettivo segreto"};
    static const UiText tchinese{"\xE6\x88\x90\xE5\xB0\xB1\xE5\xB7\xB2\xE8\xA7\xA3\xE9\x8E\x96", "\xE6\x88\x90\xE5\xB0\xB1",
        "\xE8\xBF\x94\xE5\x9B\x9E", "\xE9\x9A\xB1\xE8\x97\x8F\xE6\x88\x90\xE5\xB0\xB1"};
    switch (language) {
    case lang_japanese: return japanese;
    case lang_german: return german;
    case lang_french: return french;
    case lang_spanish: return spanish;
    case lang_italian: return italian;
    case lang_tchinese: return tchinese;
    default: return english;
    }
}

std::string format_unlock_time(uint64_t filetime, bool utc) {
    FILETIME ft{DWORD(filetime), DWORD(filetime >> 32)}, local{};
    if (!utc) { if (!FileTimeToLocalFileTime(&ft, &local)) local = ft; }
    else local = ft;
    SYSTEMTIME st{};
    if (!FileTimeToSystemTime(&local, &st)) return {};
    char text[32];
    std::snprintf(text, sizeof(text), "%04u/%02u/%02u %02u:%02u", unsigned(st.wYear), unsigned(st.wMonth), unsigned(st.wDay),
                  unsigned(st.wHour), unsigned(st.wMinute));
    return text;
}

std::vector<size_t> menu_order(const ach::AchievementTable& table, const std::map<uint32_t, uint64_t>& unlocked) {
    std::vector<size_t> done, locked;
    for (size_t i = 0; i < table.items.size(); ++i) (unlocked.contains(table.items[i].id) ? done : locked).push_back(i);
    std::stable_sort(done.begin(), done.end(), [&](size_t a, size_t b) {
        return unlocked.at(table.items[a].id) > unlocked.at(table.items[b].id);
    });
    done.insert(done.end(), locked.begin(), locked.end());
    return done;
}
Trophy trophy_for(size_t unlocked, size_t total) {
    if (total && unlocked >= total) return Trophy::gold;
    if (total && unlocked * 2 >= total) return Trophy::silver;
    return Trophy::bronze;
}
ToastFrame toast_frame(double t) {
    ToastFrame f;
    if (t < 0) return f;
    if (t >= toast_in + toast_hold + toast_out) { f.done = true; return f; }
    const auto ease = [](double x) { x = std::clamp(x, 0.0, 1.0); return float(1 - (1 - x) * (1 - x) * (1 - x)); };
    if (t < toast_in) { const float e = ease(t / toast_in); f.opacity = e; f.reveal = 0.12f + 0.88f * e; }
    else if (t < toast_in + toast_hold) { f.opacity = 1; f.reveal = 1; }
    else { const float e = ease((t - toast_in - toast_hold) / toast_out); f.opacity = 1 - e; f.reveal = 1 - 0.88f * e; }
    return f;
}
size_t scroll_first(size_t selection, size_t first, size_t count, size_t visible) {
    if (count <= visible) return 0;
    if (selection < first) first = selection;
    if (selection >= first + visible) first = selection + 1 - visible;
    return (std::min)(first, count - visible);
}

// ---- Controller ----
Controller::Controller(std::shared_ptr<const Catalog> catalog, std::map<uint32_t, uint64_t> unlocked, Options options)
    : catalog_(std::move(catalog)), options_(std::move(options)), unlocked_(std::move(unlocked)) {
    if (!catalog_) throw std::invalid_argument("achievement UI without a catalog");
    if (!options_.pause_active) options_.pause_active = [] { return ach_hooks::pause_menu_active(); };
    if (!options_.painter) options_.painter = [] { return make_painter(); };
    if (options_.asynchronous) thread_ = std::thread([this] { worker(); });
    else inline_painter_ = options_.painter();
}
Controller::~Controller() {
    { std::lock_guard lock(mutex_); stopping_ = true; }
    if (from_mydata_) ach_hooks::mydata_active.store(false, std::memory_order_release);
    work_ready_.notify_all();
    if (thread_.joinable()) thread_.join();
}
double Controller::now() const {
    if (options_.clock) return options_.clock();
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void Controller::worker() {
    SetThreadDescription(GetCurrentThread(), L"Core achievement UI");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_ptr<Painter> painter;
    try { painter = options_.painter(); }
    catch (const std::exception& error) { std::fprintf(stderr, "ACH UI painter failed: %s\n", error.what()); }
    std::unique_lock lock(mutex_);
    for (;;) {
        work_ready_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
        if (stopping_) return;
        auto job = std::move(jobs_.front()); jobs_.pop_front(); ++running_;
        lock.unlock();
        std::shared_ptr<live::Image> image;
        try { if (painter) image = job.second(*painter); }
        catch (const std::exception& error) { std::fprintf(stderr, "ACH UI raster failed key=%s: %s\n", job.first.c_str(), error.what()); }
        lock.lock();
        --running_;
        pending_.erase(job.first);
        if (image) images_[job.first] = std::move(image);
        work_done_.notify_all();
    }
}
void Controller::wait_idle() {
    std::unique_lock lock(mutex_);
    work_done_.wait(lock, [&] { return stopping_ || (jobs_.empty() && running_ == 0); });
}
std::shared_ptr<const live::Image> Controller::image_locked(const std::string& key,
                                                            std::function<std::shared_ptr<live::Image>(Painter&)> job) {
    if (auto it = images_.find(key); it != images_.end()) return it->second;
    if (pending_.contains(key)) return nullptr;
    if (!options_.asynchronous) {
        std::shared_ptr<live::Image> image;
        try { if (inline_painter_) image = job(*inline_painter_); }
        catch (const std::exception& error) { std::fprintf(stderr, "ACH UI raster failed key=%s: %s\n", key.c_str(), error.what()); }
        if (!image) return nullptr;
        return images_[key] = std::move(image);
    }
    pending_.insert(key);
    jobs_.emplace_back(key, std::move(job));
    work_ready_.notify_one();
    return nullptr;
}

void Controller::unlocked(uint32_t id, uint64_t filetime) {
    std::lock_guard lock(mutex_);
    if (!catalog_->table.find(id)) return;
    unlocked_.try_emplace(id, filetime);
    if (open_) order_ = menu_order(catalog_->table, unlocked_);
    if (options_.config.notifications) queue_.push_back(id);  // otherwise data only (already saved by the store)
}
void Controller::open_locked(double t) {
    open_ = true; open_time_ = t;
    order_ = menu_order(catalog_->table, unlocked_);
    selection_ = first_ = 0;
    held_direction_ = 0;
    // A notification on screen goes back to the queue and replays after the menu closes.
    if (current_) { queue_.push_front(*current_); current_.reset(); current_started_ = false; }
    if (options_.config.sound) ach_hooks::request_sound(from_mydata_ ? ach_hooks::pack_sound(18,1) : options_.config.sound_open);
}
void Controller::close_locked(double) {
    open_ = false;
    if (from_mydata_) wait_release_ = true;
    // Free the menu images (re-rasterised on the next open); the GPU cache ages them out.
    for (auto it = images_.begin(); it != images_.end();)
        if (it->first.starts_with("row:") || it->first.starts_with("panel:") || it->first.starts_with("hl:")) it = images_.erase(it);
        else ++it;
    if (options_.config.sound) ach_hooks::request_sound(options_.config.sound_close);
}
bool Controller::open_menu(bool from_mydata) {
    std::lock_guard lock(mutex_);
    if (options_.config.menu == MenuMode::off) return false;
    if (!open_) {
        from_mydata_ = from_mydata; wait_release_ = from_mydata;
        if (from_mydata) ach_hooks::mydata_active.store(true, std::memory_order_release);
        open_locked(now());
    }
    return true;
}
void Controller::close_menu() { std::lock_guard lock(mutex_); if (open_) close_locked(now()); }
void Controller::move_locked(int delta) {
    if (order_.empty()) return;
    const auto last = int64_t(order_.size()) - 1;
    selection_ = size_t(std::clamp<int64_t>(int64_t(selection_) + delta, 0, last));
    first_ = scroll_first(selection_, first_, order_.size());
}

PadState Controller::filter(const PadState& pad) {
    std::array<PadState,4> pads{pad};
    filter(pads); return pads[0];
}
void Controller::filter(std::array<PadState,4>& pads) {
    std::lock_guard lock(mutex_);
    const bool hold_page = from_mydata_;
    if (hold_page && wait_release_) {
        const bool neutral = std::all_of(pads.begin(), pads.end(), [](const PadState& p) {
            return !p.connected || (!p.buttons && !p.lt && !p.rt && std::abs(int(p.lx)) < 8000 &&
                std::abs(int(p.ly)) < 8000 && std::abs(int(p.rx)) < 8000 && std::abs(int(p.ry)) < 8000);
        });
        if (neutral) {
            wait_release_ = false; previous_buttons_ = suppressed_ = 0; suppress_sticks_ = false;
            if (!open_) { from_mydata_ = false; ach_hooks::mydata_active.store(false, std::memory_order_release); }
        }
    } else pads[0] = filter_locked(pads[0]);
    if (hold_page) for (auto& pad : pads) { const bool connected = pad.connected; pad = {}; pad.connected = connected; }
}
PadState Controller::filter_locked(const PadState& pad) {
    const double t = now();
    const uint16_t buttons = pad.connected ? pad.buttons : 0;
    const uint16_t pressed = buttons & ~previous_buttons_;
    previous_buttons_ = buttons;
    PadState neutral; neutral.connected = pad.connected;
    if (!open_) {
        if (options_.config.menu == MenuMode::hotkey && (pressed & button_back) && !options_.pause_active()) {
            open_locked(t);
            return neutral;
        }
        // Buttons still held from the menu stay hidden until released, so closing with B does not also act on
        // the pause screen; sticks stay neutral until centred.
        suppressed_ &= buttons;
        PadState out = pad;
        out.buttons &= uint16_t(~suppressed_);
        if (suppress_sticks_) {
            if (std::abs(int(pad.lx)) < 8000 && std::abs(int(pad.ly)) < 8000) suppress_sticks_ = false;
            else out.lx = out.ly = 0;
        }
        return out;
    }
    if (pressed & (button_b | button_back)) {
        close_locked(t);
        suppressed_ = buttons;
        suppress_sticks_ = std::abs(int(pad.lx)) >= 8000 || std::abs(int(pad.ly)) >= 8000;
        return neutral;
    }
    // Up/down from the D-pad or the left stick, with repeat (0.4 s, then every 0.1 s); LB/RB page.
    int direction = 0;
    if ((buttons & button_up) || pad.ly > 16384) direction -= 1;
    if ((buttons & button_down) || pad.ly < -16384) direction += 1;
    if (!pad.connected) direction = 0;
    if (direction != held_direction_) {
        held_direction_ = direction;
        if (direction) { move_locked(direction); held_since_ = t; repeat_at_ = t + 0.4; }
    } else if (direction && t >= repeat_at_) {
        move_locked(direction); repeat_at_ = t + 0.1;
    }
    if (pressed & button_lb) move_locked(-int(layout::visible_rows));
    if (pressed & button_rb) move_locked(int(layout::visible_rows));
    (void)button_start;  // Start (and everything else) is swallowed while the menu is open.
    return neutral;
}

void Controller::frame(float ppu, std::vector<live::OverlaySprite>& out, float width) {
    std::lock_guard lock(mutex_);
    if (ppu <= 0) return;
    if (ppu != ppu_) { ppu_ = ppu; images_.clear(); }
    photo_frame(ppu,out,width);
    const double t = now();
    const auto key = [&](std::string base) { return base + "@" + std::to_string(int(std::lround(ppu * 1000))); };
    const auto language = options_.config.language;
    const auto& text = ui_text(language);
    const auto catalog = catalog_;
    const auto sprite = [&](std::shared_ptr<const live::Image> image, float x, float y, float alpha) {
        live::OverlaySprite s;
        s.image = std::move(image); s.x = x; s.y = y; s.native = true; s.tint = {1, 1, 1, alpha};
        s.width = float(s.image->width) / ppu; s.height = float(s.image->height) / ppu;
        out.push_back(std::move(s));
    };
    if (!open_) {
        // Notification queue: one at a time.
        if (!options_.config.notifications) { queue_.clear(); current_.reset(); }
        if (!current_ && !queue_.empty()) { current_ = queue_.front(); queue_.pop_front(); current_started_ = false; }
        if (current_) {
            const auto* item = catalog->table.find(*current_);
            const std::string header = text.unlocked;
            auto image = image_locked(key("toast:" + std::to_string(*current_) + ":" + std::to_string(language)),
                [header, item, language, ppu, catalog](Painter& p) {
                    return p.toast({header, item ? item->label.get(language) : std::string(),
                                    item ? catalog->icon(item->image_id) : std::span<const uint8_t>{}, language}, ppu);
                });
            if (image) {
                if (!current_started_) {
                    current_started_ = true; current_start_ = t;
                    if (options_.config.sound) ach_hooks::request_sound(options_.config.sound_unlock);
                }
                const auto f = toast_frame(t - current_start_);
                if (f.done) {
                    images_.erase(key("toast:" + std::to_string(*current_) + ":" + std::to_string(language)));
                    current_.reset();
                } else {
                    const float w = float(image->width) / ppu;
                    sprite(image, 640 - w / 2, layout::toast_top, f.opacity);
                    out.back().reveal = f.reveal;
                }
            }
        }
        return;
    }
    // Menu.
    const float fade = float(std::clamp((t - open_time_) / 0.15, 0.0, 1.0));
    live::OverlaySprite dim; dim.full_screen = true; dim.tint = {0, 0, 0, 0.62f * fade};
    out.push_back(dim);
    size_t done = 0;
    for (const auto& item : catalog->table.items) done += unlocked_.contains(item.id);
    const std::string count = std::to_string(done) + " / " + std::to_string(catalog->table.items.size());
    const PanelContent panel{text.title, count, text.back, trophy_for(done, catalog->table.items.size()), language};
    if (auto image = image_locked(key("panel:" + std::to_string(language) + ":" + count),
                                  [panel, ppu](Painter& p) { return p.panel(panel, ppu); }))
        sprite(image, layout::panel_x, layout::panel_y, fade);
    else return;  // nothing else until the frame exists
    const size_t rows = (std::min)(layout::visible_rows, order_.size());
    if (rows) {
        if (auto image = image_locked(key("hl:"), [ppu](Painter& p) { return p.highlight(ppu); }))
            sprite(image, layout::row_x, layout::list_top + float(selection_ - first_) * layout::row_height, fade);
    }
    for (size_t r = 0; r < rows; ++r) {
        const auto* item = &catalog->table.items[order_[first_ + r]];
        const auto when = unlocked_.find(item->id);
        const bool unlocked = when != unlocked_.end();
        const uint64_t time = unlocked ? when->second : 0;
        const auto row_key = key("row:" + std::to_string(item->id) + ":" + std::to_string(language) + ":" +
                                 (unlocked ? std::to_string(time) : std::string("locked")));
        const std::string secret = text.secret;
        // Content is built only when the row is not cached yet (on the rasteriser).
        if (auto image = image_locked(row_key, [item, unlocked, time, secret, language, ppu, catalog](Painter& p) {
                RowContent row;
                row.unlocked = unlocked;
                row.name = item->label.get(language);
                row.description = unlocked ? item->description.get(language)
                                  : item->secret() ? secret
                                  : !item->unachieved.by_language.empty() ? item->unachieved.get(language) : item->description.get(language);
                row.date = unlocked ? format_unlock_time(time) : std::string();
                row.icon = catalog->icon(item->image_id);
                row.language = language;
                return p.row(row, ppu);
            }))
            sprite(image, layout::row_x, layout::list_top + float(r) * layout::row_height + (layout::row_height - layout::row_inner) / 2, fade);
    }
    if (order_.size() > layout::visible_rows) {
        const float track = float(layout::visible_rows) * layout::row_height;
        live::OverlaySprite bar; bar.x = layout::scroll_x; bar.y = layout::list_top; bar.width = layout::scroll_width; bar.height = track;
        bar.tint = {1, 1, 1, 0.12f * fade}; out.push_back(bar);
        const float thumb = track * float(layout::visible_rows) / float(order_.size());
        bar.y = layout::list_top + (track - thumb) * float(first_) / float(order_.size() - layout::visible_rows);
        bar.height = thumb; bar.tint = {1, 0.82f, 0.24f, 0.9f * fade}; out.push_back(bar);
    }
}

void Controller::photo_frame(float ppu,std::vector<live::OverlaySprite>& out,float width) {
    namespace photo=live::photo;
    const auto state=photo::mode.frame(false);
    if(!state.active)return;
    const auto key=[&](std::string s){return "photo:"+s+"@"+std::to_string(int(std::lround(ppu*1000)));};
    const auto sprite=[&](std::shared_ptr<const live::Image> image,float x,float y,float scale=1.0f) {
        if(!image)return;
        live::OverlaySprite s;s.image=std::move(image);s.x=x;s.y=y;s.native=scale==1;
        s.width=float(s.image->width)/ppu*scale;s.height=float(s.image->height)/ppu*scale;out.push_back(std::move(s));
    };
    if(state.bar) {
        const auto hints=photo::hints(state.device,state.camera.speed,state.menu,player1_keys(),state.target,state.camera.orbit);
        const float available=width-2*(1280-layout::hint_right);
        float total=0;
        std::vector<std::shared_ptr<const live::Image>> bar;
        for(const auto& hint:hints) {
            auto image=image_locked(key("hint:"+hint.key+":"+hint.text),[hint,ppu](Painter& p){return p.hint({hint.text,lang_english,hint.key},ppu);});
            if(!image)return;
            total+=(bar.empty()?0:6)+float(image->width)/ppu;
            bar.push_back(std::move(image));
        }
        const float scale=std::min(1.0f,available/total);
        float x=(1280-total*scale)/2;
        for(const auto& image:bar) {
            sprite(image,x,layout::hint_bottom-float(image->height)/ppu*scale,scale);
            x+=(float(image->width)/ppu+6)*scale;
        }
    }
    if(!state.menu)return;
    const bool pending=state.waiting || state.values!=state.wanted;
    PanelContent panel{"Photo Mode",pending?"Applying...":"", "",Trophy::bronze,lang_english,true};
    const auto background=image_locked(key(pending?"panel:wait":"panel:ready"),[panel,ppu](Painter& p){return p.panel(panel,ppu);});
    if(!background)return;
    // Seven rows: the photo panel is one row taller than the achievements panel and starts higher (achievement_canvas.cpp).
    constexpr float lift=40;
    sprite(background,24,layout::panel_y-lift);
    sprite(image_locked(key("highlight"),[ppu](Painter& p){return p.highlight(ppu);}),40,layout::list_top-lift+state.selection*layout::row_height);
    if(!out.empty()){out.back().width=448;out.back().native=false;}
    for(unsigned i=0;i<photo::menu_rows;++i) {
        std::string value=i<photo::menu_speed?live::gfx_value(state.values,photo::menu_options[i]):i==photo::menu_speed?photo::speed_names[state.camera.speed]:state.scene_fov>0?[&]{char text[24];std::snprintf(text,sizeof(text),"%.1f\xC2\xB0",state.camera.fov?state.camera.fov:state.scene_fov);return std::string(text);}():"Waiting for scene";
        if(i==2)value=state.values.transparency_aa==3?"CLEAR":state.values.transparency_aa?"FULL":"OFF";
        if(i==2 && state.values.transparency_aa && !state.values.msaa)value+=" (needs MSAA)";
        if(i<photo::menu_speed && live::gfx_value(state.values,photo::menu_options[i])!=live::gfx_value(state.wanted,photo::menu_options[i]))value+="  -> "+(i==2?std::string(state.wanted.transparency_aa==3?"CLEAR":state.wanted.transparency_aa?"FULL":"OFF"):live::gfx_value(state.wanted,photo::menu_options[i]));
        RowContent row{photo::menu_names[i],value,"",{},true,lang_english,true};
        if(i==photo::menu_fov && state.scene_fov>0)row.slider=(std::clamp(state.camera.fov?state.camera.fov:state.scene_fov,20.0,90.0)-20)/70;
        sprite(image_locked(key("row:"+std::to_string(i)+":"+value),[row,ppu](Painter& p){return p.row(row,ppu);}),
            40,layout::list_top-lift+i*layout::row_height+(layout::row_height-layout::row_inner)/2);
    }
}

bool Controller::menu_open() const { std::lock_guard lock(mutex_); return open_; }
size_t Controller::selection() const { std::lock_guard lock(mutex_); return selection_; }
size_t Controller::first_row() const { std::lock_guard lock(mutex_); return first_; }
std::vector<uint32_t> Controller::menu_ids() const {
    std::lock_guard lock(mutex_);
    std::vector<uint32_t> ids;
    for (const auto i : menu_order(catalog_->table, unlocked_)) ids.push_back(catalog_->table.items[i].id);
    return ids;
}
std::optional<uint32_t> Controller::showing() const { std::lock_guard lock(mutex_); return current_; }
size_t Controller::queued() const { std::lock_guard lock(mutex_); return queue_.size(); }

std::shared_ptr<Controller> install(std::span<const uint8_t> xex_header, const ach::ImageRead& image_read,
                                    const std::filesystem::path& store_file, uint64_t xuid, uint32_t game_language) {
    const auto config = read_config(game_language);
    installed.reset();
    if (!config.notifications && config.menu == MenuMode::off) { std::fprintf(stderr, "ACH UI off (settings)\n"); return nullptr; }
    if (!input_script()) {
        std::fprintf(stderr, "ACH UI menu needs live or scripted input; notifications only\n");
    }
    try {
        auto xdbf = ach::read_title_xdbf(xex_header, image_read);
        if (!xdbf) { std::fprintf(stderr, "ACH UI disabled: no XDBF\n"); return nullptr; }
        auto catalog = std::make_shared<Catalog>();
        catalog->table = ach::parse_achievements(*xdbf);
        catalog->xdbf = std::move(*xdbf);
        // Read the profile's unlocks; later unlocks arrive through the unlock callback.
        ach::AchievementStore store(store_file, xuid);
        store.load();
        Controller::Options options;
        options.config = config;
        auto controller = std::make_shared<Controller>(catalog, store.snapshot(), std::move(options));
        ach::set_unlock_callback([weak = std::weak_ptr<Controller>(controller)](const ach::Achievement& item, uint64_t time) {
            if (auto c = weak.lock()) c->unlocked(item.id, time);
        });
        if (input_script() && config.menu != MenuMode::off) {
            add_pad_filter([weak = std::weak_ptr<Controller>(controller)](std::array<PadState,4>& pads) {
                if(auto c=weak.lock())c->filter(pads);
            });
            installed = controller;
        }
        live::set_overlay_source(controller);
        std::fprintf(stderr, "ACH UI ready achievements=%zu unlocked=%zu notifications=%d menu=%s language=%u sound=%d\n",
                     catalog->table.items.size(), store.snapshot().size(), int(config.notifications),
                     config.menu == MenuMode::pause ? "pause" : config.menu == MenuMode::hotkey ? "hotkey" : "off",
                     config.language, int(config.sound));
        return controller;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "ACH UI disabled: %s\n", error.what());
        return nullptr;
    }
}
}  // namespace core::ach_ui

namespace core::mydata_ach {
bool available() { return !ach_ui::installed.expired(); }
bool open_menu() {
    if (auto controller=ach_ui::installed.lock()) return controller->open_menu(true);
    return false;
}
}
