#include "render/LineRenderer.h"

#include <cstring>

#include "ShaderShared.h"

namespace sc {

LineRenderer::LineRenderer(rhi::Device& device, rhi::PixelFormat outputFormat) : device_(device) {
    pipeline_ = device_.createRenderPipeline({.vertexEntry = "lineVertex",
                                              .fragmentEntry = "lineFragment",
                                              .colorFormat = outputFormat,
                                              .blend = rhi::BlendMode::Alpha,
                                              .topology = rhi::PrimitiveTopology::Triangle,
                                              .debugName = "lines"});
}

void LineRenderer::begin(const View& view) {
    view_ = view;
    segments_.clear();
}

void LineRenderer::addLine(const DVec3& a, const DVec3& b, Rgba8 color, float widthPx) {
    if (color.a == 0) return;
    // Camera-relative in double precision, then narrowed: keeps lines steady at any distance.
    DVec3 ra = a - view_.eye, rb = b - view_.eye;
    segments_.push_back({float(ra.x), float(ra.y), float(ra.z), float(rb.x), float(rb.y), float(rb.z), color,
                         widthPx * view_.pixelScale});
}

void LineRenderer::addCircle(const DVec3& c, double r, const DVec3& u, const DVec3& v, Rgba8 color, float widthPx,
                             int n) {
    DVec3 prev = c + u * r;
    for (int i = 1; i <= n; ++i) {
        double t = 2.0 * kPi * i / n;
        DVec3 p = c + (u * std::cos(t) + v * std::sin(t)) * r;
        addLine(prev, p, color, widthPx);
        prev = p;
    }
}

void LineRenderer::flush(rhi::CommandList& cmd, rhi::Texture* target) {
    if (segments_.empty()) return;
    auto& buf = ring_[ringIndex_];
    ringIndex_ = (ringIndex_ + 1) % kRingSize;
    size_t bytes = segments_.size() * sizeof(Segment);
    if (!buf || buf->size() < bytes)
        buf = device_.createBuffer({.size = std::max<size_t>(bytes * 2, 64 * 1024),
                                    .memory = rhi::MemoryUsage::CpuToGpu,
                                    .debugName = "line segments"});
    std::memcpy(buf->mapped(), segments_.data(), bytes);

    LineUniforms u{};
    std::memcpy(u.viewProj.m, view_.viewProj.m, sizeof u.viewProj.m);
    u.viewportWidth = float(view_.width);
    u.viewportHeight = float(view_.height);

    cmd.beginRenderPass({.colorTarget = target, .load = rhi::LoadOp::Load, .label = "lines"});
    cmd.setPipeline(pipeline_.get());
    cmd.setBuffer(rhi::ShaderStage::Vertex, kLineBufSegments, buf.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kLineBufUniforms, &u, sizeof u);
    cmd.draw(rhi::PrimitiveTopology::Triangle, 6, 0, uint32_t(segments_.size()));
    cmd.endRenderPass();
}

}  // namespace sc
