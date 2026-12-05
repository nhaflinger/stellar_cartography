#include "data/SkyDome.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace sc::data {

bool SkyDome::load(const std::string& path) {
    rgba.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char header[48] = {};
    if (!f.read(header, 32) || std::memcmp(header, "SCSK", 4) != 0) return false;
    uint16_t version, headerSize;
    std::memcpy(&version, header + 4, 2);
    std::memcpy(&headerSize, header + 6, 2);
    std::memcpy(&width, header + 8, 4);
    std::memcpy(&height, header + 12, 4);
    std::memcpy(&magZero, header + 16, 4);
    std::memcpy(&magMin, header + 20, 4);
    if (headerSize > 32 && !f.read(header + 32, std::min<std::streamsize>(headerSize, 48) - 32)) return false;
    if (version >= 2 && headerSize >= 44) std::memcpy(emission, header + 24, 12);
    if (version < 1 || version > 2 || headerSize < 32 || width == 0 || height == 0 || width > 16384 || height > 16384) return false;
    f.seekg(headerSize);
    rgba.resize(size_t(width) * height * 4);
    if (!f.read(reinterpret_cast<char*>(rgba.data()), std::streamsize(rgba.size() * 2))) {
        rgba.clear();
        return false;
    }
    return true;
}

}  // namespace sc::data
