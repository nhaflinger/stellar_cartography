#pragma once

// Streams the star tree (data::StarTree) to the GPU and draws it.
//
// Each frame, nodes are opened largest-looking first (angular size of their cube from the eye)
// until the point budget is spent. An opened node's points are all drawn: the ones bright enough
// to see as stars, the rest as single pixels of a half-size glow target, which together make the
// Milky Way's glow. Every subtree left unopened is drawn into the glow target as soft blobs of
// its summed light: as the non-empty cells of its light grid (8^3 cells of its cube, light.bin)
// where the tree has them, else as one blob. A node's points are sorted brightest first, so the stars a node can show are a
// prefix of them: each pass draws only the range of points it might need.
//
// A node is only opened once its points are on the GPU: a pool of fixed slots (one node each),
// filled by a loader thread from the memory-mapped points file, least recently used slots reused
// first. Until it arrives, a node is drawn as its blob.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "ShaderShared.h"
#include "data/StarTree.h"
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

struct StarTreePhotometry {
    float magReference = 6.5f;   // apparent magnitude drawn at flux 1 (with the gains)
    float exposure = 1.0f;
    float pointSize = 2.5f;      // pixels
    float fluxCutoff = 1.5e-3f;
    float starSaturation = 1.8f;
    float glowSaturation = 1.0f;
};

class StarTreeStream {
public:
    // tree must outlive the stream.
    StarTreeStream(rhi::Device& device, const data::StarTree& tree);
    ~StarTreeStream();

    // Chooses this frame's nodes for the view, asks for missing ones, and fills the frame's buffers.
    void prepare(const View& view, const StarTreePhotometry& ph);
    // The glow passes (additive), each into its own target; scale: image pixels per target pixel
    // (each way). The unopened subtrees' blobs and grids (smooth: a coarse target), and the opened
    // nodes' points too faint to see (a finer one, then smoothed: many points to a pixel are slow).
    void drawGlowBlobs(rhi::CommandList& cmd, uint32_t width, uint32_t height, float scale);
    void drawGlowPoints(rhi::CommandList& cmd, uint32_t width, uint32_t height, float scale);
    // The stars bright enough to see, as points (into the HDR target, additive).
    void drawStars(rhi::CommandList& cmd);
    // Blocks until the nodes a view wants are loaded (startup, screenshots): at most `seconds`.
    void warmUp(const View& view, double seconds = 10.0);

    uint32_t pointBudget = 16'000'000;
    // The faint points drawn into the glow target (a sample of them if there are more).
    uint64_t glowPointBudget = 2'000'000;
    // Nodes out of the view count for this much of their size when choosing which to open (they
    // still get some points, so turning round does not start from blobs).
    double outOfViewWeight = 0.2;
    // An unopened node is drawn as its light grid only if its cells look smaller than this (radians).
    double maxCellAngle = 0.035;
    struct Stats {
        uint32_t opened = 0, splats = 0, grids = 0, waiting = 0;
        uint64_t cells = 0;
        uint64_t points = 0, starPoints = 0, glowPoints = 0;  // in the budget; drawn by each pass
    };
    const Stats& stats() const { return stats_; }

private:
    struct Selection {
        std::vector<uint32_t> open;
        std::vector<uint32_t> splat;
        uint64_t points = 0;
        uint32_t waiting = 0;
    };
    struct NodeDraw {
        TreeDraw draw;
        uint32_t starEnd;    // points [0, starEnd) may be stars
        uint32_t glowBegin;  // points [glowBegin, count) may be glow
        uint32_t count;
    };
    void select(const View& view, Selection& out);
    int32_t allocateSlot();
    void loaderLoop();
    uint32_t brighterThan(const data::StarTreeNode& n, int code) const;  // points with m code <= code

    rhi::Device& device_;
    const data::StarTree& tree_;
    std::unique_ptr<rhi::RenderPipeline> starPipeline_, glowPipeline_, splatPipeline_, cellPipeline_;
    std::unique_ptr<rhi::Buffer> cells_;  // every node's light grid cells (light.bin), resident
    std::unique_ptr<rhi::Buffer> pool_;
    std::array<std::unique_ptr<rhi::Buffer>, 3> splatRing_, gridRing_;
    size_t ring_ = 0;
    uint32_t slotCount_ = 0, slotPoints_ = 0;

    // Per node: its slot (-1 none), its state (0 absent, 1 loading, 2 on the GPU), last frame used.
    std::vector<int32_t> slotOf_;
    std::unique_ptr<std::atomic<uint8_t>[]> state_;
    std::vector<uint64_t> lastUsed_;
    std::vector<int32_t> nodeInSlot_;   // per slot: its node, -1 free
    uint64_t frame_ = 0;

    // This frame (prepare).
    std::vector<NodeDraw> draws_;
    rhi::Buffer* gridDraws_ = nullptr;  // unopened nodes drawn as their light grids
    uint32_t gridCount_ = 0;
    rhi::Buffer* splats_ = nullptr;
    float starTable_[256][4] = {}, glowTable_[256][4] = {};
    TreeUniforms uniforms_{};

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::pair<uint32_t, int32_t>> queue_;  // (node, slot) to load
    bool quit_ = false;
    std::thread loader_;
    Stats stats_;
};

}  // namespace sc
