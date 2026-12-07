#include "data/StarTree.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace sc::data {

StarTree::~StarTree() {
    if (points_) munmap(const_cast<StarTreePoint*>(points_), mappedBytes_);
    if (light_) munmap(const_cast<uint8_t*>(light_), lightBytes_);
}

namespace {
const void* mapFile(const std::string& path, size_t& bytes) {
    const int fd = open(path.c_str(), O_RDONLY);
    struct stat st {};
    if (fd < 0) return nullptr;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        close(fd);
        return nullptr;
    }
    bytes = size_t(st.st_size);
    void* p = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? nullptr : p;
}
}  // namespace

bool StarTree::load(const std::string& dir) {
    std::ifstream f(dir + "nodes.bin", std::ios::binary);
    if (!f) return false;
    char h[48];
    if (!f.read(h, sizeof h) || std::memcmp(h, "SCTR", 4) != 0) return false;
    uint16_t version, headerBytes;
    uint32_t nodeCount, nodeBytes;
    uint64_t pointCount;
    std::memcpy(&version, h + 4, 2);
    std::memcpy(&headerBytes, h + 6, 2);
    std::memcpy(&nodeCount, h + 8, 4);
    std::memcpy(&pointCount, h + 12, 8);
    std::memcpy(&nodeCapacity, h + 28, 4);
    std::memcpy(&mZero, h + 32, 4);
    std::memcpy(&mStep, h + 36, 4);
    std::memcpy(&nodeBytes, h + 44, 4);
    if (version != 1 || nodeBytes != sizeof(StarTreeNode) || nodeCount == 0) {
        std::fprintf(stderr, "star tree: unsupported nodes.bin (version %u, node size %u)\n", version, nodeBytes);
        return false;
    }
    if (!f.read(reinterpret_cast<char*>(colour), sizeof colour)) return false;
    nodes.resize(nodeCount);
    f.seekg(headerBytes);
    if (!f.read(reinterpret_cast<char*>(nodes.data()), std::streamsize(nodes.size() * sizeof(StarTreeNode)))) {
        nodes.clear();
        return false;
    }

    const void* p = mapFile(dir + "points.bin", mappedBytes_);
    if (!p || mappedBytes_ < pointCount * sizeof(StarTreePoint)) {
        if (p) munmap(const_cast<void*>(p), mappedBytes_);
        nodes.clear();
        return false;
    }
    points_ = static_cast<const StarTreePoint*>(p);
    pointCount_ = pointCount;

    // The light grids (optional).
    if (const void* l = mapFile(dir + "light.bin", lightBytes_)) {
        light_ = static_cast<const uint8_t*>(l);
        uint16_t lv = 0, lh = 0;
        uint32_t ln = 0, grid = 0, cells = 0;
        std::memcpy(&lv, light_ + 4, 2);
        std::memcpy(&lh, light_ + 6, 2);
        std::memcpy(&ln, light_ + 8, 4);
        std::memcpy(&grid, light_ + 12, 4);
        std::memcpy(&cells, light_ + 16, 4);
        const size_t need = size_t(lh) + size_t(ln) * sizeof(StarTreeGridRange) + size_t(cells) * sizeof(StarTreeCell);
        if (std::memcmp(light_, "SCTL", 4) == 0 && lv == 1 && ln == nodeCount && grid > 0 && lightBytes_ >= need) {
            gridSize_ = grid;
            gridIndex_ = reinterpret_cast<const StarTreeGridRange*>(light_ + lh);
            gridCells_ = reinterpret_cast<const StarTreeCell*>(light_ + lh + size_t(ln) * sizeof(StarTreeGridRange));
            gridCellCount_ = cells;
        } else {
            std::fprintf(stderr, "star tree: light.bin does not match nodes.bin; drawing nodes as single blobs\n");
        }
    }
    return true;
}

}  // namespace sc::data
