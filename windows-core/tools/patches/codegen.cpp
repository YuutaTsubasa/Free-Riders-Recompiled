// Same pinned recompiler, with the decoded PE replaced before any analysis.
#include "recompiler.h"
#include "../xex_image.h"
#include <xxhash.h>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc == 6 && std::string_view(argv[1]) == "--hash") {
            auto bytes = LoadFile(argv[2]);
            const auto offset = std::stoull(argv[4]), length = std::stoull(argv[5]);
            // Xenia hashes after SetupLibraryImports installs sc 2/blr/nop/nop.
            if (!sfr::is_supported_xex(bytes)) throw std::runtime_error("unsupported hash XEX");
            auto image = Image::ParseImage(bytes.data(), bytes.size());
            if (!image.data || !length || offset > image.size || length > image.size-offset)
                throw std::runtime_error("hash span outside image");
            const auto decoded = LoadFile(argv[3]);
            if (decoded.size() != image.size || memcmp(decoded.data(), image.data.get(), decoded.size()))
                throw std::runtime_error("decoded image mismatch; regenerate from pinned XEX");
            constexpr uint8_t thunk[] = {0x44,0,0,0x42, 0x4E,0x80,0,0x20, 0x60,0,0,0, 0x60,0,0,0};
            for (const auto& symbol : image.symbols) {
                if (!symbol.name.starts_with("__imp__") || symbol.size != sizeof(thunk))
                    throw std::runtime_error("unsupported Xenia hash import");
                memcpy(image.data.get()+symbol.address-image.base, thunk, sizeof(thunk));
            }
            fmt::println("{:016X}", XXH3_64bits(image.data.get()+offset, length));
            return 0;
        }
        if (argc != 4) throw std::runtime_error("usage: patch_codegen config context-header patched-image | --hash xex decoded-image offset length");
        Recompiler recompiler;
        if (!recompiler.LoadConfig(argv[1])) return 1;
        const auto bytes = LoadFile(argv[3]);
        if (bytes.size() != recompiler.image.size) throw std::runtime_error("patched PE size mismatch");
        memcpy(recompiler.image.data.get(), bytes.data(), bytes.size());
        recompiler.Analyse();
        const auto entry = recompiler.image.symbols.find(recompiler.image.entry_point);
        if (entry != recompiler.image.symbols.end()) entry->name = "_xstart";
        recompiler.Recompile(argv[2]);
        return 0;
    } catch (const std::exception& error) {
        fmt::println(stderr, "{}", error.what());
        return 1;
    }
}
