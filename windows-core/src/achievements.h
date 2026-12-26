// SPDX-License-Identifier: GPL-3.0-or-later
// Offline achievements: the XDBF/SPA table from the title's XEX resources, a per-profile local store and the
// achievement enumerator. Host-only (no guest memory access) so it is unit-testable; the XAM glue is in
// guest_services.cpp. XDBF layout from the public Free60 XDBF documentation; the title's own data is parsed at
// run time and nothing from it is hard-coded.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace core::ach {

// XDBF language ids (XSTR table ids in namespace 3).
constexpr uint32_t language_english = 1;

// XACHIEVEMENT_DETAILS flag bits (XUser SDK).
constexpr uint32_t flag_type_mask = 0x7;
constexpr uint32_t flag_show_unachieved = 0x8;
constexpr uint32_t flag_achieved_online = 0x10000;
constexpr uint32_t flag_achieved = 0x20000;

// XUserCreateAchievementEnumerator detail flags.
constexpr uint32_t detail_label = 0x1;
constexpr uint32_t detail_description = 0x2;
constexpr uint32_t detail_unachieved = 0x4;
constexpr uint32_t detail_tfc = 0x20;

struct LocalizedText {
    std::map<uint32_t, std::string> by_language;  // UTF-8
    // The requested language, else English, else the first present, else empty.
    const std::string& get(uint32_t language) const;
};

struct Achievement {
    uint32_t id = 0;
    uint16_t label_id = 0, description_id = 0, unachieved_id = 0;
    uint32_t image_id = 0;
    uint32_t gamerscore = 0;
    uint32_t flags = 0;  // XDBF flags: type (low 3 bits), 0x8 = show unachieved description
    LocalizedText label, description, unachieved;
    bool secret() const { return !(flags & flag_show_unachieved); }
};

struct AchievementTable {
    uint32_t title_id = 0;
    std::vector<uint32_t> languages;  // string table languages present
    std::vector<Achievement> items;
    uint32_t total_gamerscore() const;
    const Achievement* find(uint32_t id) const;
};

// ---- XDBF container ----
struct XdbfEntry {
    uint16_t name_space = 0;
    uint64_t id = 0;
    uint32_t offset = 0, length = 0;  // offset is already relative to the start of the buffer
};
class Xdbf {
public:
    // Throws std::runtime_error on malformed data. The buffer must outlive this object.
    explicit Xdbf(std::span<const uint8_t> bytes);
    std::span<const uint8_t> find(uint16_t name_space, uint64_t id) const;  // empty when absent
    const std::vector<XdbfEntry>& entries() const { return entries_; }
private:
    std::span<const uint8_t> bytes_;
    std::vector<XdbfEntry> entries_;
};
constexpr uint16_t xdbf_ns_metadata = 1, xdbf_ns_image = 2, xdbf_ns_strings = 3;

// Throws std::runtime_error on malformed data.
AchievementTable parse_achievements(std::span<const uint8_t> xdbf_bytes);

// ---- XEX resources ----
struct XexResource { std::string name; uint32_t address = 0, size = 0; };
// Resource table (optional header 0x2FF) of a decoded XEX header. Empty when there is none.
std::vector<XexResource> xex_resources(std::span<const uint8_t> header);
using ImageRead = std::function<bool(uint32_t address, uint8_t* out, size_t size)>;
// Finds the resource that holds an XDBF (checked by its magic) and reads it through image_read.
std::optional<std::vector<uint8_t>> read_title_xdbf(std::span<const uint8_t> header, const ImageRead& image_read);
// The same from the prepared image directory (image.bin, image.tsv, xex_header.bin), read only.
std::optional<std::vector<uint8_t>> read_title_xdbf_from_directory(const std::filesystem::path& image_directory);

// ---- local store ----
// <save_directory>/<XUID 16 hex digits>/achievements.json, written as a temporary file and renamed over the
// original. {"version":1,"xuid":"E000...","unlocked":[{"id":6,"time":133...}]}; time is a FILETIME.
std::filesystem::path store_path(const std::filesystem::path& save_directory, uint64_t xuid);
uint64_t current_filetime();

class AchievementStore {
public:
    enum class Result { unlocked, already_unlocked, write_failed };
    explicit AchievementStore(std::filesystem::path file, uint64_t xuid = 0);
    // Reads the file. A missing file is an empty store; an unreadable one is moved aside to *.corrupt and the
    // store starts empty (returns false in that case only).
    bool load();
    // Idempotent: the first unlock persists the original time, later ones change nothing.
    Result unlock(uint32_t id, uint64_t filetime);
    std::optional<uint64_t> unlocked_at(uint32_t id) const;
    std::map<uint32_t, uint64_t> snapshot() const;
    const std::filesystem::path& path() const { return file_; }
private:
    bool write_locked() const;
    std::filesystem::path file_;
    uint64_t xuid_ = 0;
    mutable std::mutex mutex_;
    std::map<uint32_t, uint64_t> unlocked_;
};

// Hook for the (later) toast: called once for each newly recorded unlock, outside any store lock.
using UnlockCallback = std::function<void(const Achievement&, uint64_t filetime)>;
void set_unlock_callback(UnlockCallback callback);
void notify_unlock(const Achievement& achievement, uint64_t filetime);

// ---- enumerator ----
// XACHIEVEMENT_DETAILS, big endian: id, label ptr, description ptr, unachieved ptr, image id, gamerscore,
// FILETIME (8 bytes), flags = 36 bytes, each followed by its UTF-16BE strings (pointers are absolute guest
// addresses inside the output buffer, 0 when the string was not requested).
constexpr uint32_t details_size = 36;

class AchievementEnumeration {
public:
    // start_index/max_items follow XUserCreateAchievementEnumerator (offset and count).
    AchievementEnumeration(const AchievementTable& table, std::map<uint32_t, uint64_t> unlocked, uint32_t language,
                           uint32_t detail_flags, uint32_t start_index, uint32_t max_items);
    // Upper bound for items records (what the title is told to allocate).
    uint32_t buffer_size() const { return uint32_t(std::min<uint64_t>(UINT32_MAX, uint64_t(item_count_) * record_bound_)); }
    uint32_t remaining() const { return uint32_t(rows_.size() - position_); }
    // Writes whole records into out[0..bytes) that will live at guest_address. Returns the item count.
    uint32_t fill(uint32_t guest_address, uint8_t* out, size_t bytes, size_t* used = nullptr);
private:
    struct Row {
        uint32_t id, image_id, gamerscore, flags;
        uint64_t filetime;
        std::u16string label, description, unachieved;
    };
    std::vector<Row> rows_;
    size_t position_ = 0;
    uint32_t detail_flags_, item_count_ = 0, record_bound_ = details_size;
};

// Handle registry for created enumerators (guest handles 0x72500004..0x725FFFFF).
bool is_enumerator_handle(uint32_t handle);
// 0 on success or an XAM error code; the new handle is stored in handle.
uint32_t register_enumerator(AchievementEnumeration enumeration, uint32_t& handle);
// 0 ok, 6 invalid handle, 18 no more items, 122 buffer too small for one record.
uint32_t enumerate(uint32_t handle, uint32_t guest_address, uint8_t* out, size_t bytes, uint32_t& items, size_t& used);
bool release_enumerator(uint32_t handle);

}  // namespace core::ach
