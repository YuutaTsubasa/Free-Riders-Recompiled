// The D3D12 pipeline library's file (src/pipeline_library_file.h): a library
// only comes back for the same adapter, driver and build, whole and unchanged.
#include "pipeline_library_file.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
sfr::PipelineLibraryIdentity identity() {
    sfr::PipelineLibraryIdentity id;
    id.vendor = 0x10de;
    id.device = 0x2684;
    id.subsystem = 0x16f310de;
    id.revision = 0xa1;
    id.driver = 0x0020000f00000a7cull;
    id.build = "0.10.84 d3d12-layout-1";
    return id;
}
void codec() {
    const std::vector<uint8_t> payload{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 255};
    const auto file = sfr::encode_pipeline_library(identity(), payload);
    std::span<const uint8_t> got;
    std::string reason;
    require(sfr::decode_pipeline_library(file, identity(), got, reason), "the same identity decodes");
    require(std::equal(got.begin(), got.end(), payload.begin(), payload.end()), "the payload comes back unchanged");
    require(got.data() >= file.data() && got.data() + got.size() == file.data() + file.size(),
            "the payload is a view into the file");

    // Anything that changes what the driver's bytes are valid for discards them.
    const auto refused = [&](sfr::PipelineLibraryIdentity other, const char* why) {
        std::span<const uint8_t> none;
        std::string text;
        require(!sfr::decode_pipeline_library(file, other, none, text), why);
        require(none.empty() && text == "identity", "a refused library names the identity and gives no bytes");
    };
    auto other = identity(); other.vendor = 0x1002; refused(other, "another vendor is refused");
    other = identity(); other.device ^= 1; refused(other, "another device is refused");
    other = identity(); other.subsystem ^= 1; refused(other, "another board is refused");
    other = identity(); other.revision ^= 1; refused(other, "another revision is refused");
    other = identity(); other.driver += 1; refused(other, "a driver update is refused");
    other = identity(); other.build = "0.10.85 d3d12-layout-1"; refused(other, "another game build is refused");
    other = identity(); other.build += "x"; refused(other, "a longer build name is refused");

    // Every truncation and every flipped bit is caught.
    for (size_t n = 0; n < file.size(); ++n) {
        std::span<const uint8_t> none;
        require(!sfr::decode_pipeline_library(std::span(file).first(n), identity(), none, reason),
                "every truncated file is refused");
        require(none.empty(), "a truncated file gives no bytes");
    }
    for (size_t i = 0; i < file.size(); ++i) {
        for (int bit = 0; bit < 8; ++bit) {
            auto corrupt = file;
            corrupt[i] ^= uint8_t(1 << bit);
            std::span<const uint8_t> none;
            require(!sfr::decode_pipeline_library(corrupt, identity(), none, reason), "every flipped bit is refused");
        }
    }
    auto appended = file;
    appended.push_back(0);
    require(!sfr::decode_pipeline_library(appended, identity(), got, reason) && reason == "size",
            "trailing bytes are refused");

    // An empty library (nothing stored yet) is valid.
    const auto empty = sfr::encode_pipeline_library(identity(), {});
    require(sfr::decode_pipeline_library(empty, identity(), got, reason) && got.empty(), "an empty library decodes");
}
void hashing() {
    std::vector<uint8_t> bytes(1000);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 7);
    const auto base = sfr::pipeline_library_hash(bytes);
    require(base == sfr::pipeline_library_hash(bytes), "the hash is deterministic");
    require(base != sfr::pipeline_library_hash(bytes, 1), "the seed changes the hash");
    for (size_t n = 0; n < 24; ++n)
        require(sfr::pipeline_library_hash(std::span(bytes).first(n)) !=
                    sfr::pipeline_library_hash(std::span(bytes).first(n + 1)),
                "lengths differ, including the tail");
    for (size_t i = 0; i < bytes.size(); i += 37) {
        auto changed = bytes;
        changed[i] ^= 0x80;
        require(sfr::pipeline_library_hash(changed) != base, "a changed byte changes the hash");
    }
    // Trailing zero bytes still count.
    const std::vector<uint8_t> a{1, 2, 3}, b{1, 2, 3, 0};
    require(sfr::pipeline_library_hash(a) != sfr::pipeline_library_hash(b), "a trailing zero changes the hash");
}
void linked() {
    sfr::LinkedShaders shaders;
    shaders[0x1234] = {1, 2, 3};
    shaders[0xffff00000000ull] = {};
    shaders[7] = std::vector<uint8_t>(300, 9);
    const auto file = sfr::encode_linked_shaders(identity(), shaders);
    require(file == sfr::encode_linked_shaders(identity(), shaders), "the same shaders make the same file");
    sfr::LinkedShaders back;
    std::string reason;
    require(sfr::decode_linked_shaders(file, identity(), back, reason) && back == shaders, "linked shaders come back");
    auto other = identity();
    other.build += " other";
    require(!sfr::decode_linked_shaders(file, other, back, reason) && back.empty() && reason == "identity",
            "linked shaders of another build are refused");
    for (size_t n = 0; n < file.size(); ++n)
        require(!sfr::decode_linked_shaders(std::span(file).first(n), identity(), back, reason) && back.empty(),
                "every truncated file of linked shaders is refused");
    // A payload whose entries overrun it, with a valid checksum, is refused too.
    std::vector<uint8_t> overrun{1, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0, 200, 0, 0, 0, 1, 2};
    require(!sfr::decode_linked_shaders(sfr::encode_pipeline_library(identity(), overrun), identity(), back, reason) &&
                reason == "entries",
            "entries that overrun the payload are refused");
    require(sfr::decode_linked_shaders(sfr::encode_linked_shaders(identity(), {}), identity(), back, reason) &&
                back.empty(),
            "an empty set decodes");
}
void files(const std::filesystem::path& root) {
    const auto path = root / "nested" / "d3d12.psolib";
    require(sfr::read_pipeline_library_file(path).empty(), "a missing library reads as empty");
    const auto first = sfr::encode_pipeline_library(identity(), std::vector<uint8_t>{9, 8, 7});
    require(sfr::write_pipeline_library_file(path, first), "the first write makes the folder and the file");
    require(sfr::read_pipeline_library_file(path) == first, "the file reads back");
    const auto second = sfr::encode_pipeline_library(identity(), std::vector<uint8_t>(100, 3));
    require(sfr::write_pipeline_library_file(path, second), "a library can be replaced");
    require(sfr::read_pipeline_library_file(path) == second, "the replacement reads back");
    require(!std::filesystem::exists(path.string() + ".new"), "no temporary file is left");
}
}

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("sfr-pipeline-library-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    try {
        codec();
        hashing();
        linked();
        files(root);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        std::filesystem::remove_all(root);
        return 1;
    }
    std::filesystem::remove_all(root);
    std::cout << "pipeline_library_file ok\n";
}
