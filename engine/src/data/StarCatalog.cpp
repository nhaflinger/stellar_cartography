#include "data/StarCatalog.h"

#include <cstring>
#include <fstream>
#include <stdexcept>

namespace sc::data {

namespace {
#pragma pack(push, 1)
struct ScstHeader {
    char magic[4];
    uint16_t version;
    uint16_t headerSize;
    uint64_t count;
    uint32_t recordSize;
    uint32_t frame;
    uint8_t reserved[8];
};
#pragma pack(pop)
static_assert(sizeof(ScstHeader) == 32);
}  // namespace

StarCatalog loadStarCatalog(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open star file: " + path);

    ScstHeader h{};
    f.read(reinterpret_cast<char*>(&h), sizeof h);
    if (!f || std::memcmp(h.magic, "SCST", 4) != 0) throw std::runtime_error(path + ": not an SCST file");
    if (h.version != 1 || h.recordSize != sizeof(StarRecord))
        throw std::runtime_error(path + ": unsupported SCST version " + std::to_string(h.version));
    if (h.frame != 1) throw std::runtime_error(path + ": unsupported coordinate frame");

    StarCatalog cat;
    cat.path = path;
    cat.stars.resize(h.count);
    f.seekg(h.headerSize);
    f.read(reinterpret_cast<char*>(cat.stars.data()), static_cast<std::streamsize>(h.count * sizeof(StarRecord)));
    if (!f) throw std::runtime_error(path + ": truncated (expected " + std::to_string(h.count) + " records)");

    // Optional physical parameters sidecar.
    std::string physPath = path.substr(0, path.find_last_of('/') + 1) + "stars.phys";
    std::ifstream pf(physPath, std::ios::binary);
    if (pf) {
        ScstHeader ph{};  // same 32-byte layout: magic, version, header size, count, record size
        pf.read(reinterpret_cast<char*>(&ph), sizeof ph);
        if (pf && std::memcmp(ph.magic, "SCPH", 4) == 0 && ph.version == 1 && ph.count == h.count &&
            ph.recordSize == sizeof(StarPhysics)) {
            cat.physics.resize(ph.count);
            pf.seekg(ph.headerSize);
            pf.read(reinterpret_cast<char*>(cat.physics.data()),
                    static_cast<std::streamsize>(ph.count * sizeof(StarPhysics)));
            if (!pf) cat.physics.clear();
        }
    }
    return cat;
}

}  // namespace sc::data
