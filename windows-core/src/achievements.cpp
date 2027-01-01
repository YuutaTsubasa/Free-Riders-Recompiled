// SPDX-License-Identifier: GPL-3.0-or-later
#include "achievements.h"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace core::ach {
namespace {
uint16_t be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }
void put16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t* p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
void put64(uint8_t* p, uint64_t v) { put32(p, uint32_t(v >> 32)); put32(p + 4, uint32_t(v)); }

std::u16string utf16(const std::string& text) {
    std::u16string out;
    for (size_t i = 0; i < text.size();) {
        const uint8_t c = uint8_t(text[i]);
        uint32_t cp = 0xFFFD; size_t length = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6) { length = 2; cp = c & 0x1F; }
        else if ((c >> 4) == 14) { length = 3; cp = c & 0x0F; }
        else if ((c >> 3) == 30) { length = 4; cp = c & 0x07; }
        if (length > 1) {
            if (i + length > text.size()) { out.push_back(0xFFFD); break; }
            bool ok = true;
            for (size_t k = 1; k < length; ++k) {
                const uint8_t d = uint8_t(text[i + k]);
                if ((d & 0xC0) != 0x80) { ok = false; break; }
                cp = cp << 6 | (d & 0x3F);
            }
            if (!ok) { cp = 0xFFFD; length = 1; }
        }
        i += length;
        if (cp >= 0x10000) { cp -= 0x10000; out.push_back(char16_t(0xD800 + (cp >> 10))); out.push_back(char16_t(0xDC00 + (cp & 0x3FF))); }
        else out.push_back(char16_t(cp));
    }
    return out;
}
}  // namespace

const std::string& LocalizedText::get(uint32_t language) const {
    static const std::string empty;
    if (auto it = by_language.find(language); it != by_language.end()) return it->second;
    if (auto it = by_language.find(language_english); it != by_language.end()) return it->second;
    return by_language.empty() ? empty : by_language.begin()->second;
}

uint32_t AchievementTable::total_gamerscore() const {
    uint32_t total = 0;
    for (const auto& item : items) total += item.gamerscore;
    return total;
}
const Achievement* AchievementTable::find(uint32_t id) const {
    for (const auto& item : items) if (item.id == id) return &item;
    return nullptr;
}

Xdbf::Xdbf(std::span<const uint8_t> bytes) : bytes_(bytes) {
    if (bytes.size() < 24 || std::memcmp(bytes.data(), "XDBF", 4)) throw std::runtime_error("not an XDBF file");
    if (be32(bytes.data() + 4) != 0x10000) throw std::runtime_error("unsupported XDBF version");
    const uint32_t table_length = be32(bytes.data() + 8), used = be32(bytes.data() + 12), free_length = be32(bytes.data() + 16);
    if (used > table_length) throw std::runtime_error("XDBF entry count exceeds its table");
    const uint64_t data_start = 24 + uint64_t(table_length) * 18 + uint64_t(free_length) * 8;
    if (data_start > bytes.size()) throw std::runtime_error("XDBF tables exceed the file");
    for (uint32_t i = 0; i < used; ++i) {
        const uint8_t* p = bytes.data() + 24 + size_t(i) * 18;
        XdbfEntry entry{be16(p), be64(p + 2), be32(p + 10), be32(p + 14)};
        const uint64_t start = data_start + entry.offset;
        if (start + entry.length > bytes.size()) throw std::runtime_error("XDBF entry exceeds the file");
        entry.offset = uint32_t(start);
        entries_.push_back(entry);
    }
}
std::span<const uint8_t> Xdbf::find(uint16_t name_space, uint64_t id) const {
    for (const auto& e : entries_)
        if (e.name_space == name_space && e.id == id) return bytes_.subspan(e.offset, e.length);
    return {};
}

AchievementTable parse_achievements(std::span<const uint8_t> xdbf_bytes) {
    const Xdbf xdbf(xdbf_bytes);
    AchievementTable table;
    if (const auto header = xdbf.find(xdbf_ns_metadata, 0x58544844); header.size() >= 16 && !std::memcmp(header.data(), "XTHD", 4))
        table.title_id = be32(header.data() + 12);
    // String tables: id = language.
    std::map<uint32_t, std::map<uint16_t, std::string>> strings;
    for (const auto& entry : xdbf.entries()) {
        if (entry.name_space != xdbf_ns_strings) continue;
        const auto data = xdbf_bytes.subspan(entry.offset, entry.length);
        if (data.size() < 14 || std::memcmp(data.data(), "XSTR", 4)) throw std::runtime_error("bad XSTR table");
        const uint32_t count = be16(data.data() + 12);
        size_t at = 14;
        auto& table_strings = strings[uint32_t(entry.id)];
        for (uint32_t i = 0; i < count; ++i) {
            if (at + 4 > data.size()) throw std::runtime_error("XSTR table truncated");
            const uint16_t id = be16(data.data() + at), length = be16(data.data() + at + 2);
            at += 4;
            if (at + length > data.size()) throw std::runtime_error("XSTR string truncated");
            table_strings[id].assign(reinterpret_cast<const char*>(data.data() + at), length);
            at += length;
        }
        table.languages.push_back(uint32_t(entry.id));
    }
    const auto xach = xdbf.find(xdbf_ns_metadata, 0x58414348);
    if (xach.size() < 14 || std::memcmp(xach.data(), "XACH", 4)) throw std::runtime_error("title has no XACH achievement table");
    const uint32_t count = be16(xach.data() + 12);
    if (14 + uint64_t(count) * 36 > xach.size()) throw std::runtime_error("XACH table truncated");
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* p = xach.data() + 14 + size_t(i) * 36;
        Achievement a;
        a.id = be16(p); a.label_id = be16(p + 2); a.description_id = be16(p + 4); a.unachieved_id = be16(p + 6);
        a.image_id = be32(p + 8);
        // This title stores the gamerscore as the 16-bit value at +12 (dword 0x000A0000 for 10 points); accept a plain
        // dword at +12 as well.
        a.gamerscore = be16(p + 12);
        if (a.gamerscore == 0 && be16(p + 14) != 0) a.gamerscore = be32(p + 12);
        a.flags = be32(p + 16);
        for (const auto language : table.languages) {
            const auto& pool = strings[language];
            const auto text = [&](uint16_t id, LocalizedText& out) {
                if (auto it = pool.find(id); it != pool.end()) out.by_language[language] = it->second;
            };
            text(a.label_id, a.label); text(a.description_id, a.description); text(a.unachieved_id, a.unachieved);
        }
        table.items.push_back(std::move(a));
    }
    std::sort(table.languages.begin(), table.languages.end());
    return table;
}

std::vector<XexResource> xex_resources(std::span<const uint8_t> header) {
    std::vector<XexResource> out;
    if (header.size() < 0x18 || std::memcmp(header.data(), "XEX2", 4)) return out;
    const uint32_t count = be32(header.data() + 0x14);
    if (0x18 + uint64_t(count) * 8 > header.size()) return out;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* p = header.data() + 0x18 + size_t(i) * 8;
        if (be32(p) != 0x000002FF) continue;
        const uint32_t offset = be32(p + 4);
        if (uint64_t(offset) + 4 > header.size()) return out;
        const uint32_t size = be32(header.data() + offset);
        for (uint32_t at = 4; at + 16 <= size && uint64_t(offset) + at + 16 <= header.size(); at += 16) {
            const uint8_t* r = header.data() + offset + at;
            XexResource resource;
            resource.name.assign(reinterpret_cast<const char*>(r), strnlen(reinterpret_cast<const char*>(r), 8));
            resource.address = be32(r + 8); resource.size = be32(r + 12);
            out.push_back(std::move(resource));
        }
    }
    return out;
}

std::optional<std::vector<uint8_t>> read_title_xdbf(std::span<const uint8_t> header, const ImageRead& image_read) {
    for (const auto& resource : xex_resources(header)) {
        uint8_t magic[4]{};
        if (resource.size < 24 || !image_read(resource.address, magic, 4) || std::memcmp(magic, "XDBF", 4)) continue;
        std::vector<uint8_t> bytes(resource.size);
        if (image_read(resource.address, bytes.data(), bytes.size())) return bytes;
    }
    return std::nullopt;
}

std::optional<std::vector<uint8_t>> read_title_xdbf_from_directory(const std::filesystem::path& directory) {
    std::ifstream header_in(directory / "xex_header.bin", std::ios::binary);
    std::ifstream image(directory / "image.bin", std::ios::binary);
    std::ifstream tsv(directory / "image.tsv");
    if (!header_in || !image || !tsv) return std::nullopt;
    uint64_t base = 0;
    for (std::string key; tsv >> key;) {
        uint64_t value; tsv >> value;
        if (key == "base") base = value;
    }
    const std::vector<uint8_t> header((std::istreambuf_iterator<char>(header_in)), {});
    return read_title_xdbf(header, [&](uint32_t address, uint8_t* out, size_t size) {
        if (address < base) return false;
        image.clear(); image.seekg(std::streamoff(address - base));
        image.read(reinterpret_cast<char*>(out), std::streamsize(size));
        return bool(image) && size_t(image.gcount()) == size;
    });
}

std::filesystem::path store_path(const std::filesystem::path& save_directory, uint64_t xuid) {
    char name[17]; std::snprintf(name, sizeof(name), "%016llX", static_cast<unsigned long long>(xuid));
    return save_directory / name / "achievements.json";
}
uint64_t current_filetime() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    return uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
}

AchievementStore::AchievementStore(std::filesystem::path file, uint64_t xuid) : file_(std::move(file)), xuid_(xuid) {}

namespace {
// Minimal reader for the store's own format: finds "unlocked":[{"id":N,"time":N},...].
struct Json {
    const std::string& s; size_t i = 0;
    void space() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
    bool eat(char c) { space(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    bool string(std::string& out) {
        if (!eat('"')) return false;
        out.clear();
        while (i < s.size() && s[i] != '"') { if (s[i] == '\\') ++i; if (i < s.size()) out.push_back(s[i++]); }
        return i < s.size() && s[i++] == '"';
    }
    bool number(uint64_t& out) {
        space(); if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
        out = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            const uint64_t digit = uint64_t(s[i] - '0');
            if (out > (UINT64_MAX - digit) / 10) return false;
            out = out * 10 + digit; ++i;
        }
        return true;
    }
    bool skip() {  // any value
        space(); if (i >= s.size()) return false;
        if (s[i] == '"') { std::string t; return string(t); }
        if (s[i] == '[' || s[i] == '{') {
            const char close = s[i] == '[' ? ']' : '}'; ++i;
            if (eat(close)) return true;
            for (;;) {
                if (close == '}') { std::string key; if (!string(key) || !eat(':')) return false; }
                if (!skip()) return false;
                if (eat(',')) continue;
                return eat(close);
            }
        }
        size_t start = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\n' && s[i] != '\r') ++i;
        return i > start;
    }
};
bool parse_store(const std::string& text, std::map<uint32_t, uint64_t>& out) {
    Json j{text};
    if (!j.eat('{')) return false;
    bool version_ok = false;
    if (!j.eat('}')) for (;;) {
        std::string key;
        if (!j.string(key) || !j.eat(':')) return false;
        if (key == "version") { uint64_t v; if (!j.number(v) || v != 1) return false; version_ok = true; }
        else if (key == "unlocked") {
            if (!j.eat('[')) return false;
            if (!j.eat(']')) for (;;) {
                if (!j.eat('{')) return false;
                uint64_t id = 0, time = 0; bool have_id = false;
                if (!j.eat('}')) for (;;) {
                    std::string field;
                    if (!j.string(field) || !j.eat(':')) return false;
                    if (field == "id") { if (!j.number(id) || id > UINT32_MAX) return false; have_id = true; }
                    else if (field == "time") { if (!j.number(time)) return false; }
                    else if (!j.skip()) return false;
                    if (j.eat(',')) continue;
                    if (!j.eat('}')) return false;
                    break;
                }
                if (!have_id) return false;
                out.emplace(uint32_t(id), time);
                if (j.eat(',')) continue;
                if (!j.eat(']')) return false;
                break;
            }
        } else if (!j.skip()) return false;
        if (j.eat(',')) continue;
        if (!j.eat('}')) return false;
        break;
    }
    return version_ok;
}
}  // namespace

bool AchievementStore::load() {
    std::lock_guard lock(mutex_);
    unlocked_.clear();
    std::error_code error;
    if (!std::filesystem::exists(file_, error)) return true;
    std::string text;
    bool read_ok;
    {
        std::ifstream in(file_, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), {});
        read_ok = !in.bad();
    }
    std::map<uint32_t, uint64_t> parsed;
    if (!read_ok || !parse_store(text, parsed)) {
        auto aside = file_; aside += ".corrupt";
        std::filesystem::remove(aside, error);
        std::filesystem::rename(file_, aside, error);
        std::fprintf(stderr, "ACH store unreadable, %s %s\n", error ? "could not move it to" : "moved to", aside.string().c_str());
        return false;
    }
    unlocked_ = std::move(parsed);
    return true;
}

bool AchievementStore::write_locked() const {
    std::ostringstream text;
    char xuid[17]; std::snprintf(xuid, sizeof(xuid), "%016llX", static_cast<unsigned long long>(xuid_));
    text << "{\n  \"version\": 1,\n  \"xuid\": \"" << xuid << "\",\n  \"unlocked\": [";
    bool first = true;
    for (const auto& [id, time] : unlocked_) {
        text << (first ? "\n" : ",\n") << "    {\"id\": " << id << ", \"time\": " << time << "}";
        first = false;
    }
    text << (first ? "]\n}\n" : "\n  ]\n}\n");
    const std::string bytes = text.str();
    std::error_code error;
    std::filesystem::create_directories(file_.parent_path(), error);
    auto temporary = file_; temporary += ".tmp";
    const HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(handle, bytes.data(), DWORD(bytes.size()), &written, nullptr) && written == bytes.size() && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!ok || !MoveFileExW(temporary.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

AchievementStore::Result AchievementStore::unlock(uint32_t id, uint64_t filetime) {
    std::lock_guard lock(mutex_);
    if (unlocked_.contains(id)) return Result::already_unlocked;
    unlocked_.emplace(id, filetime);
    if (!write_locked()) { unlocked_.erase(id); return Result::write_failed; }
    return Result::unlocked;
}
std::optional<uint64_t> AchievementStore::unlocked_at(uint32_t id) const {
    std::lock_guard lock(mutex_);
    if (auto it = unlocked_.find(id); it != unlocked_.end()) return it->second;
    return std::nullopt;
}
std::map<uint32_t, uint64_t> AchievementStore::snapshot() const {
    std::lock_guard lock(mutex_);
    return unlocked_;
}

AchievementEnumeration::AchievementEnumeration(const AchievementTable& table, std::map<uint32_t, uint64_t> unlocked,
                                               uint32_t language, uint32_t detail_flags, uint32_t start_index, uint32_t max_items)
    : detail_flags_(detail_flags) {
    uint32_t longest = 0;
    for (size_t i = start_index; i < table.items.size() && rows_.size() < max_items; ++i) {
        const auto& a = table.items[i];
        Row row{a.id, a.image_id, a.gamerscore, a.flags & 0xFFFF, 0, utf16(a.label.get(language)), {}, utf16(a.unachieved.get(language))};
        const auto when = unlocked.find(a.id);
        if (when != unlocked.end()) { row.filetime = when->second; row.flags |= flag_achieved; }
        // The description a locked achievement shows is its "how to unlock" text.
        row.description = utf16(when == unlocked.end() && !a.unachieved.by_language.empty() ? a.unachieved.get(language) : a.description.get(language));
        uint32_t chars = 3;
        if (detail_flags & detail_label) chars += uint32_t(row.label.size());
        if (detail_flags & detail_description) chars += uint32_t(row.description.size());
        if (detail_flags & detail_unachieved) chars += uint32_t(row.unachieved.size());
        longest = std::max(longest, chars);
        rows_.push_back(std::move(row));
    }
    item_count_ = uint32_t(rows_.size());
    record_bound_ = details_size + longest * 2;
}

uint32_t AchievementEnumeration::fill(uint32_t guest_address, uint8_t* out, size_t bytes, size_t* used_out) {
    uint32_t items = 0; size_t used = 0;
    while (position_ < rows_.size()) {
        const Row& row = rows_[position_];
        const size_t label = (detail_flags_ & detail_label) ? (row.label.size() + 1) * 2 : 0;
        const size_t description = (detail_flags_ & detail_description) ? (row.description.size() + 1) * 2 : 0;
        const size_t unachieved = (detail_flags_ & detail_unachieved) ? (row.unachieved.size() + 1) * 2 : 0;
        const size_t total = details_size + label + description + unachieved;
        if (used + total > bytes) break;
        uint8_t* p = out + used;
        const uint32_t base = guest_address + uint32_t(used);
        uint32_t at = base + details_size;
        const auto place = [&](const std::u16string& text, size_t size, uint8_t* pointer_field) {
            if (!size) { put32(pointer_field, 0); return; }
            put32(pointer_field, at);
            uint8_t* w = out + (at - guest_address);
            for (size_t i = 0; i < text.size(); ++i) put16(w + i * 2, text[i]);
            put16(w + text.size() * 2, 0);
            at += uint32_t(size);
        };
        put32(p, row.id);
        place(row.label, label, p + 4);
        place(row.description, description, p + 8);
        place(row.unachieved, unachieved, p + 12);
        put32(p + 16, row.image_id); put32(p + 20, row.gamerscore); put64(p + 24, row.filetime); put32(p + 32, row.flags);
        used += total; ++items; ++position_;
    }
    if (used_out) *used_out = used;
    return items;
}

namespace {
std::mutex callback_mutex;
UnlockCallback& callback() { static UnlockCallback c; return c; }
}
void set_unlock_callback(UnlockCallback value) { std::lock_guard lock(callback_mutex); callback() = std::move(value); }
void notify_unlock(const Achievement& achievement, uint64_t filetime) {
    UnlockCallback copy;
    { std::lock_guard lock(callback_mutex); copy = callback(); }
    if (copy) copy(achievement, filetime);
}

namespace {
std::mutex registry_mutex;
std::map<uint32_t, AchievementEnumeration>& registry() { static std::map<uint32_t, AchievementEnumeration> r; return r; }
uint32_t next_handle = 0x72500004;
constexpr uint32_t handle_end = 0x72600000;
}
bool is_enumerator_handle(uint32_t handle) { return handle >= 0x72500000 && handle < handle_end; }
uint32_t register_enumerator(AchievementEnumeration enumeration, uint32_t& handle) {
    std::lock_guard lock(registry_mutex);
    if (next_handle >= handle_end) return 8;
    handle = next_handle; next_handle += 4;
    registry().emplace(handle, std::move(enumeration));
    return 0;
}
uint32_t enumerate(uint32_t handle, uint32_t guest_address, uint8_t* out, size_t bytes, uint32_t& items, size_t& used) {
    std::lock_guard lock(registry_mutex);
    const auto it = registry().find(handle);
    items = 0; used = 0;
    if (it == registry().end()) return 6;
    if (!it->second.remaining()) return 18;
    items = it->second.fill(guest_address, out, bytes, &used);
    return items ? 0 : 122;
}
bool release_enumerator(uint32_t handle) {
    std::lock_guard lock(registry_mutex);
    return registry().erase(handle) != 0;
}

}  // namespace core::ach
