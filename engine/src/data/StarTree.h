#pragma once

// The star tree (star_tree/, docs/data-format.md): Gaia DR4's stars fainter than G = 12 as a
// brightest-first octree around the Sun. The nodes are read into memory (about 32 MB); the points
// (16 GB) are memory-mapped and copied to the GPU node by node as views need them
// (render/StarTreeStream).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sc::data {

struct StarTreeLight {
    float lum;          // sum of 10^(-0.4 M) (absolute V)
    float r, g, b;      // light-weighted colour (linear, brightest channel 1)
    float cx, cy, cz;   // light-weighted centroid, parsecs
    float rad;          // light-weighted RMS distance from the centroid, parsecs
};

struct StarTreeNode {
    double center[3];   // parsecs, Galactic frame
    double half;        // half the cube's edge, parsecs
    uint64_t first;     // its first point in points.bin
    uint32_t count;     // its own points
    uint8_t depth;
    uint8_t pad[3];
    int32_t child[8];   // node index per octant (bit 0: +x, 1: +y, 2: +z), -1 none
    float mBright, mFaint, mBrightBelow;
    StarTreeLight own, all;  // its own points' light, and its whole subtree's
    uint8_t pad2[4];
};
static_assert(sizeof(StarTreeNode) == 160, "StarTreeNode must match nodes.bin");

// A point: position in its node's cube (q -> center - half + (q + 0.5) / 65536 * 2 half),
// absolute V code, colour code.
struct StarTreePoint {
    uint16_t x, y, z;
    uint8_t m, c;
};
static_assert(sizeof(StarTreePoint) == 8, "StarTreePoint must match points.bin");

// A cell of a node's light grid (light.bin): the subtree's light in one of grid^3 cells of the
// node's cube (cell = ix + grid (iy + grid iz)), as a fraction of all.lum, with its colour.
struct StarTreeCell {
    uint16_t cell;
    uint16_t lum;      // half float
    uint8_t r, g, b, pad;
};
static_assert(sizeof(StarTreeCell) == 8, "StarTreeCell must match light.bin");

struct StarTreeGridRange {
    uint32_t first, count;
};

class StarTree {
public:
    StarTree() = default;
    StarTree(const StarTree&) = delete;
    StarTree& operator=(const StarTree&) = delete;
    ~StarTree();

    // dir: the star_tree directory (with a trailing slash). False if absent or malformed.
    bool load(const std::string& dir);
    bool empty() const { return nodes.empty(); }

    const StarTreePoint* points() const { return points_; }
    // The light grids (light.bin; empty without it): per node its range of cells.
    bool hasGrids() const { return gridCells_ != nullptr; }
    uint32_t gridSize() const { return gridSize_; }
    const StarTreeGridRange* gridIndex() const { return gridIndex_; }
    const StarTreeCell* gridCells() const { return gridCells_; }
    uint64_t gridCellCount() const { return gridCellCount_; }
    uint64_t pointCount() const { return pointCount_; }

    std::vector<StarTreeNode> nodes;
    float colour[256][4] = {};  // linear RGB per colour code
    float mZero = -10.0f, mStep = 0.125f;  // absolute V = mZero + code * mStep
    uint32_t nodeCapacity = 32768;

private:
    const StarTreePoint* points_ = nullptr;
    uint64_t pointCount_ = 0;
    size_t mappedBytes_ = 0;
    const uint8_t* light_ = nullptr;
    size_t lightBytes_ = 0;
    const StarTreeGridRange* gridIndex_ = nullptr;
    const StarTreeCell* gridCells_ = nullptr;
    uint64_t gridCellCount_ = 0;
    uint32_t gridSize_ = 0;
};

}  // namespace sc::data
