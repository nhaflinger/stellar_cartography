#include "render/StarTreeStream.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <queue>

#include "ShaderShared.h"

namespace sc {

static_assert(sizeof(TreeDraw) == 32, "TreeDraw layout must match the shader");
static_assert(sizeof(TreeGridDraw) == 32, "TreeGridDraw layout must match the shader");
static_assert(sizeof(TreeSplat) == 32, "TreeSplat layout must match the shader");
static_assert(sizeof(TreeUniforms) == 96, "TreeUniforms layout must match the shader");

namespace {
constexpr uint32_t kMaxSplats = 1u << 16;
constexpr uint32_t kMaxGrids = 1u << 16;
constexpr uint32_t kMaxRequestsPerFrame = 256;
constexpr uint64_t kSlotQuietFrames = 4;  // a slot is reused only once no frame in flight reads it
}  // namespace

StarTreeStream::StarTreeStream(rhi::Device& device, const data::StarTree& tree) : device_(device), tree_(tree) {
    slotPoints_ = tree.nodeCapacity;
    size_t poolMb = 1024;
    if (const char* e = std::getenv("SC_TREE_POOL_MB")) poolMb = size_t(std::max(64, std::atoi(e)));
    slotCount_ = uint32_t(poolMb * 1024 * 1024 / (size_t(slotPoints_) * sizeof(data::StarTreePoint)));
    pool_ = device_.createBuffer({.size = size_t(slotCount_) * slotPoints_ * sizeof(data::StarTreePoint),
                                  .memory = rhi::MemoryUsage::CpuToGpu,
                                  .debugName = "star tree pool"});
    for (auto& b : splatRing_)
        b = device_.createBuffer({.size = kMaxSplats * sizeof(TreeSplat), .memory = rhi::MemoryUsage::CpuToGpu,
                                  .debugName = "star tree blobs"});
    for (auto& b : gridRing_)
        b = device_.createBuffer({.size = kMaxGrids * sizeof(TreeGridDraw), .memory = rhi::MemoryUsage::CpuToGpu,
                                  .debugName = "star tree grids"});
    starPipeline_ = device_.createRenderPipeline({.vertexEntry = "treeStarVertex",
                                                  .fragmentEntry = "starFragment",
                                                  .colorFormat = rhi::PixelFormat::RGBA16Float,
                                                  .blend = rhi::BlendMode::Additive,
                                                  .topology = rhi::PrimitiveTopology::Point,
                                                  .debugName = "star tree stars"});
    glowPipeline_ = device_.createRenderPipeline({.vertexEntry = "treeGlowVertex",
                                                  .fragmentEntry = "treeGlowFragment",
                                                  .colorFormat = rhi::PixelFormat::RGBA16Float,
                                                  .blend = rhi::BlendMode::Additive,
                                                  .topology = rhi::PrimitiveTopology::Point,
                                                  .debugName = "star tree glow"});
    splatPipeline_ = device_.createRenderPipeline({.vertexEntry = "treeSplatVertex",
                                                   .fragmentEntry = "treeSplatFragment",
                                                   .colorFormat = rhi::PixelFormat::RGBA16Float,
                                                   .blend = rhi::BlendMode::Additive,
                                                   .topology = rhi::PrimitiveTopology::Triangle,
                                                   .debugName = "star tree blobs"});
    cellPipeline_ = device_.createRenderPipeline({.vertexEntry = "treeCellVertex",
                                                  .fragmentEntry = "treeCellFragment",
                                                  .colorFormat = rhi::PixelFormat::RGBA16Float,
                                                  .blend = rhi::BlendMode::Additive,
                                                  .topology = rhi::PrimitiveTopology::Point,
                                                  .debugName = "star tree cells"});
    if (tree.hasGrids())
        cells_ = device_.createBuffer({.size = size_t(tree.gridCellCount()) * sizeof(data::StarTreeCell),
                                       .memory = rhi::MemoryUsage::GpuOnly,
                                       .initialData = tree.gridCells(),
                                       .debugName = "star tree light grids"});
    const size_t n = tree.nodes.size();
    slotOf_.assign(n, -1);
    state_ = std::make_unique<std::atomic<uint8_t>[]>(n);
    for (size_t i = 0; i < n; ++i) state_[i].store(0, std::memory_order_relaxed);
    lastUsed_.assign(n, 0);
    nodeInSlot_.assign(slotCount_, -1);
    loader_ = std::thread([this] { loaderLoop(); });
}

StarTreeStream::~StarTreeStream() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (loader_.joinable()) loader_.join();
}

void StarTreeStream::loaderLoop() {
    auto* pool = static_cast<data::StarTreePoint*>(pool_->mapped());
    for (;;) {
        std::pair<uint32_t, int32_t> job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || !queue_.empty(); });
            if (quit_) return;
            job = queue_.front();
            queue_.pop_front();
        }
        const data::StarTreeNode& nd = tree_.nodes[job.first];
        std::memcpy(pool + size_t(job.second) * slotPoints_, tree_.points() + nd.first,
                    size_t(nd.count) * sizeof(data::StarTreePoint));
        state_[job.first].store(2, std::memory_order_release);
    }
}

int32_t StarTreeStream::allocateSlot() {
    // A free slot, else the least recently used one that no frame in flight still reads.
    int32_t best = -1;
    uint64_t bestUsed = UINT64_MAX;
    for (uint32_t s = 0; s < slotCount_; ++s) {
        const int32_t node = nodeInSlot_[s];
        if (node < 0) return int32_t(s);
        if (state_[node].load(std::memory_order_acquire) != 2) continue;  // still loading
        const uint64_t used = lastUsed_[node];
        if (used + kSlotQuietFrames <= frame_ && used < bestUsed) best = int32_t(s), bestUsed = used;
    }
    if (best >= 0) {
        const int32_t old = nodeInSlot_[best];
        state_[old].store(0, std::memory_order_relaxed);
        slotOf_[old] = -1;
    }
    return best;
}

void StarTreeStream::select(const View& view, Selection& out) {
    const DVec3 eye = view.eye;
    // The view's cone: its half-diagonal angle.
    const double th = std::tan(0.5 * double(view.fovY)), ta = th * double(view.width) / double(std::max(view.height, 1u));
    const double viewHalf = std::atan(std::sqrt(th * th + ta * ta));
    out.open.clear();
    out.splat.clear();
    out.points = 0;
    out.waiting = 0;
    const auto& nodes = tree_.nodes;
    auto priority = [&](uint32_t i) {
        const data::StarTreeNode& n = nodes[i];
        const double d = length(DVec3{n.center[0], n.center[1], n.center[2]} - eye);
        const double r = n.half * 1.7320508075688772;  // the cube's bounding sphere
        if (d <= r) return 1e30;
        const double ang = r / (d - r);               // its angular radius, at most
        // In view if its bounding cone meets the view's.
        const DVec3 to = (DVec3{n.center[0], n.center[1], n.center[2]} - eye) / d;
        const double off = std::acos(std::clamp(dot(to, view.forward), -1.0, 1.0));
        return off - std::asin(std::min(r / d, 1.0)) <= viewHalf ? ang : ang * outOfViewWeight;
    };
    std::priority_queue<std::pair<double, uint32_t>> heap;
    heap.push({priority(0), 0});
    uint32_t requests = 0;
    std::vector<std::pair<uint32_t, int32_t>> jobs;
    while (!heap.empty()) {
        const uint32_t i = heap.top().second;
        heap.pop();
        const data::StarTreeNode& n = nodes[i];
        if (!(n.all.lum > 0.0f)) continue;
        bool open = false;
        if (out.points + n.count <= pointBudget) {
            const uint8_t st = state_[i].load(std::memory_order_acquire);
            if (st == 2) {
                open = true;
            } else {
                ++out.waiting;
                if (st == 0 && requests < kMaxRequestsPerFrame) {
                    const int32_t slot = allocateSlot();
                    if (slot >= 0) {
                        nodeInSlot_[slot] = int32_t(i);
                        slotOf_[i] = slot;
                        state_[i].store(1, std::memory_order_relaxed);
                        jobs.push_back({i, slot});
                        ++requests;
                    }
                }
            }
        }
        lastUsed_[i] = frame_;
        if (!open) {
            out.splat.push_back(i);
            continue;
        }
        out.open.push_back(i);
        out.points += n.count;
        for (int32_t c : n.child)
            if (c >= 0) heap.push({priority(uint32_t(c)), uint32_t(c)});
    }
    if (!jobs.empty()) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& j : jobs) queue_.push_back(j);
        }
        wake_.notify_one();
    }
}

void StarTreeStream::warmUp(const View& view, double seconds) {
    const auto t0 = std::chrono::steady_clock::now();
    Selection sel;
    for (;;) {
        ++frame_;
        select(view, sel);
        if (sel.waiting == 0) break;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > seconds) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

uint32_t StarTreeStream::brighterThan(const data::StarTreeNode& n, int code) const {
    if (code < 0) return 0;
    if (code >= 255) return n.count;
    const data::StarTreePoint* p = tree_.points() + n.first;
    return uint32_t(std::partition_point(p, p + n.count, [&](const data::StarTreePoint& q) { return int(q.m) <= code; }) - p);
}

namespace {
// Saturation as the star shader's (Stars.metal): about the luma, brightest channel back to 1.
void saturated(const float* c, float s, float* out) {
    const float luma = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    float mx = 1e-4f;
    for (int k = 0; k < 3; ++k) out[k] = std::max(luma + (c[k] - luma) * s, 0.0f), mx = std::max(mx, out[k]);
    for (int k = 0; k < 3; ++k) out[k] /= mx;
}
}  // namespace

void StarTreeStream::prepare(const View& view, const StarTreePhotometry& ph) {
    ++frame_;
    Selection sel;
    select(view, sel);

    // Flux at 1 pc per magnitude code: 10^(-0.4 (M + 5 log10(1) - 5 - ref)) x exposure.
    float fluxAt1[256];
    for (int m = 0; m < 256; ++m)
        fluxAt1[m] = std::pow(10.0f, -0.4f * (tree_.mZero + float(m) * tree_.mStep - 5.0f - ph.magReference)) * ph.exposure;
    for (int k = 0; k < 256; ++k) {
        saturated(tree_.colour[k], ph.starSaturation, starTable_[k]);
        saturated(tree_.colour[k], ph.glowSaturation, glowTable_[k]);
        starTable_[k][3] = glowTable_[k][3] = fluxAt1[k];
    }
    // The faintest code still a star at distance d: fluxAt1[m] / d^2 >= cutoff.
    auto lastStarCode = [&](double d) {
        const double need = double(ph.fluxCutoff) * d * d;
        int lo = -1;
        while (lo < 255 && double(fluxAt1[lo + 1]) >= need) ++lo;  // fluxAt1 falls with the code
        return lo;
    };

    draws_.clear();
    stats_ = {};
    stats_.opened = uint32_t(sel.open.size());
    stats_.waiting = sel.waiting;
    stats_.points = sel.points;
    for (uint32_t i : sel.open) {
        const data::StarTreeNode& n = tree_.nodes[i];
        // Nearest and farthest the node's cube is from the eye.
        double dn2 = 0, df2 = 0;
        const double e[3] = {view.eye.x, view.eye.y, view.eye.z};
        for (int k = 0; k < 3; ++k) {
            const double a = std::abs(e[k] - n.center[k]);
            dn2 += std::max(a - n.half, 0.0) * std::max(a - n.half, 0.0);
            df2 += (a + n.half) * (a + n.half);
        }
        // One code of margin each way: the shaders decide exactly.
        const uint32_t starEnd = brighterThan(n, std::min(lastStarCode(std::sqrt(dn2)) + 1, 255));
        const uint32_t glowBegin = brighterThan(n, lastStarCode(std::sqrt(df2)) - 1);
        const DVec3 lo = DVec3{n.center[0] - n.half, n.center[1] - n.half, n.center[2] - n.half} - view.eye;
        NodeDraw d{};
        d.draw = {float(lo.x), float(lo.y), float(lo.z), float(2.0 * n.half / 65536.0),
                  uint32_t(slotOf_[i]) * slotPoints_, glowBegin, 1, 0};
        d.starEnd = starEnd;
        d.glowBegin = glowBegin;
        d.count = n.count;
        draws_.push_back(d);
        stats_.starPoints += starEnd;
        stats_.glowPoints += n.count - glowBegin;
    }

    // Unopened subtrees: as their light grids where there are any, else as single blobs.
    splats_ = splatRing_[ring_].get();
    gridDraws_ = gridRing_[ring_].get();
    ring_ = (ring_ + 1) % splatRing_.size();
    gridCount_ = 0;
    auto* gd = static_cast<TreeGridDraw*>(gridDraws_->mapped());
    auto* sp = static_cast<TreeSplat*>(splats_->mapped());
    const float flux10 = std::pow(10.0f, 0.4f * (5.0f + ph.magReference)) * ph.exposure;  // per unit of lum, at 1 pc
    const uint32_t grid = tree_.gridSize();
    for (uint32_t i : sel.splat) {
        const data::StarTreeNode& n = tree_.nodes[i];
        const data::StarTreeLight& a = n.all;
        // A node whose cells would look large is drawn as one blob: so near, its light is smooth
        // at the scale of its cells anyway, and hundreds of large blobs would cost far more.
        const double dist = length(DVec3{n.center[0], n.center[1], n.center[2]} - view.eye);
        const bool smallCells = 2.0 * n.half / grid < maxCellAngle * std::max(dist - n.half * 1.7320508, 1e-9);
        if (cells_ && tree_.gridIndex()[i].count > 0 && smallCells && gridCount_ < kMaxGrids) {
            const DVec3 lo = DVec3{n.center[0] - n.half, n.center[1] - n.half, n.center[2] - n.half} - view.eye;
            const float edge = float(2.0 * n.half / grid);
            const data::StarTreeGridRange r = tree_.gridIndex()[i];
            gd[gridCount_++] = {float(lo.x), float(lo.y), float(lo.z), edge, a.lum * flux10, 0.4f * edge,
                                r.first, r.count};
            stats_.cells += r.count;
            continue;
        }
        if (stats_.splats >= kMaxSplats) continue;
        const DVec3 c = DVec3{a.cx, a.cy, a.cz} - view.eye;
        float rgb[3];
        const float col[3] = {a.r, a.g, a.b};
        saturated(col, ph.glowSaturation, rgb);
        sp[stats_.splats++] = {float(c.x), float(c.y), float(c.z), std::max(a.rad, 1e-3f) * 0.57735027f, rgb[0], rgb[1], rgb[2],
                               a.lum * flux10};
    }
    stats_.grids = gridCount_;

    std::memcpy(uniforms_.viewProj.m, view.viewProj.m, sizeof uniforms_.viewProj.m);
    uniforms_.fluxCutoff = ph.fluxCutoff;
    uniforms_.pointSize = ph.pointSize;
    uniforms_.glowEnergy = 3.14159265f * ph.pointSize * ph.pointSize / 24.0f;
    uniforms_.pixelAngle = view.fovY / float(view.height);
    uniforms_.viewportWidth = float(view.width);
    uniforms_.viewportHeight = float(view.height);
    uniforms_.gridSize = tree_.gridSize();
}

namespace {
TreeUniforms glowUniforms(const TreeUniforms& base, uint32_t width, uint32_t height, float scale) {
    TreeUniforms u = base;
    u.glowEnergy /= scale * scale;  // a target pixel spreads over scale^2 pixels of the image
    u.pixelAngle *= scale;
    u.viewportWidth = float(width);
    u.viewportHeight = float(height);
    return u;
}
}  // namespace

void StarTreeStream::drawGlowBlobs(rhi::CommandList& cmd, uint32_t width, uint32_t height, float scale) {
    const TreeUniforms u = glowUniforms(uniforms_, width, height, scale);
    if (stats_.splats > 0) {
        cmd.setPipeline(splatPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kTreeBufPoints, splats_);
        cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufUniforms, &u, sizeof u);
        cmd.draw(rhi::PrimitiveTopology::Triangle, 6, 0, stats_.splats);
    }
    if (gridCount_ > 0) {
        cmd.setPipeline(cellPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kTreeBufPoints, cells_.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufUniforms, &u, sizeof u);
        const auto* gd = static_cast<const TreeGridDraw*>(gridDraws_->mapped());
        for (uint32_t g = 0; g < gridCount_; ++g) {
            cmd.setBuffer(rhi::ShaderStage::Vertex, kTreeBufDraw, gridDraws_, size_t(g) * sizeof(TreeGridDraw));
            cmd.draw(rhi::PrimitiveTopology::Point, gd[g].count, 0);
        }
    }
}

void StarTreeStream::drawGlowPoints(rhi::CommandList& cmd, uint32_t width, uint32_t height, float scale) {
    const TreeUniforms u = glowUniforms(uniforms_, width, height, scale);
    if (draws_.empty()) return;
    cmd.setPipeline(glowPipeline_.get());
    cmd.setBuffer(rhi::ShaderStage::Vertex, kTreeBufPoints, pool_.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufUniforms, &u, sizeof u);
    cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufTable, glowTable_, sizeof glowTable_);
    // Too many faint points to a pixel cost blending time and change nothing: draw every stride-th
    // one (sorted by brightness, so a fair sample), each with stride times its light.
    const uint32_t stride = uint32_t(std::max<uint64_t>(1, (stats_.glowPoints + glowPointBudget - 1) / glowPointBudget));
    for (const NodeDraw& d : draws_) {
        if (d.glowBegin >= d.count) continue;
        TreeDraw td = d.draw;
        td.stride = stride;
        const uint32_t n = (d.count - d.glowBegin + stride - 1) / stride;
        cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufDraw, &td, sizeof td);
        cmd.draw(rhi::PrimitiveTopology::Point, n, 0);
    }
}

void StarTreeStream::drawStars(rhi::CommandList& cmd) {
    if (draws_.empty()) return;
    cmd.setPipeline(starPipeline_.get());
    cmd.setBuffer(rhi::ShaderStage::Vertex, kTreeBufPoints, pool_.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufUniforms, &uniforms_, sizeof uniforms_);
    cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufTable, starTable_, sizeof starTable_);
    for (const NodeDraw& d : draws_) {
        if (d.starEnd == 0) continue;
        cmd.setBytes(rhi::ShaderStage::Vertex, kTreeBufDraw, &d.draw, sizeof d.draw);
        cmd.draw(rhi::PrimitiveTopology::Point, d.starEnd, 0);
    }
}

}  // namespace sc
