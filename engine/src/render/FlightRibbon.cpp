#include "render/FlightRibbon.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ShaderShared.h"

namespace sc {

FlightRibbon::FlightRibbon(rhi::Device& device, rhi::PixelFormat outputFormat) : device_(device) {
    pipeline_ = device_.createRenderPipeline({.vertexEntry = "ribbonVertex",
                                              .fragmentEntry = "ribbonFragment",
                                              .colorFormat = outputFormat,
                                              .blend = rhi::BlendMode::Alpha,
                                              .topology = rhi::PrimitiveTopology::Triangle,
                                              .debugName = "flight ribbon"});
}

void FlightRibbon::draw(rhi::CommandList& cmd, rhi::Texture* target, const View& view,
                        const OrbitCamera::RouteDisplay& route, float time) {
    if (!route.path || route.opacity <= 0 || route.toTau <= route.fromTau) return;
    const FlightPath& path = *route.path;
    const DVec3 up{0, 0, 1};

    // Centre-line points from the camera's position to the end of the revealed route.
    struct Point {
        DVec3 pos;
        double sigma, s, tau;
    };
    std::vector<Point> pts;
    auto add = [&](double tau) {
        FlightPath::Sample smp = path.atTau(tau);
        pts.push_back({smp.pos, smp.sigma, smp.s, tau});
    };
    add(route.fromTau);
    for (const auto& s : path.samples())
        if (s.tau > route.fromTau && s.tau < route.toTau) add(s.tau);
    add(route.toTau);
    if (pts.size() < 2) return;

    // Road scale: the route's local scale at the camera.
    const double scale = pts.front().sigma;
    const double pixelAngle = double(view.fovY) / std::max(1.0, double(view.height));
    const double minHalf = 0.5 * minPixels * view.pixelScale * pixelAngle;  // per unit distance

    // Chevron phase at the camera: advance by the distance flown, in road widths.
    if (lastPath_ != &path || pts.front().s < lastS_) uOffset_ = 0;
    else uOffset_ += (pts.front().s - lastS_) / (2.0 * halfWidth * scale);
    lastPath_ = &path;
    lastS_ = pts.front().s;

    vertices_.clear();
    DVec3 side{1, 0, 0};
    struct Edge {
        DVec3 l, r;  // camera-relative
        double u;
    };
    std::vector<Edge> edges(pts.size());
    double uAcc = uOffset_;
    DVec3 prevCentre;
    double prevW = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        DVec3 t = pts[std::min(i + 1, pts.size() - 1)].pos - pts[i > 0 ? i - 1 : 0].pos;
        DVec3 c = cross(t, up);
        double cl = length(c);
        if (cl > 1e-12 * length(t)) side = c * (1.0 / cl);  // level ribbon; keep last side if vertical
        double k = std::min(pts[i].sigma, scale);
        DVec3 centre = pts[i].pos - up * (drop * k);
        double w = std::max(halfWidth * k, minHalf * length(centre - view.eye));
        if (i > 0) uAcc += length(centre - prevCentre) / (w + prevW);  // in road widths (2w)
        prevCentre = centre, prevW = w;
        edges[i] = {centre - side * w - view.eye, centre + side * w - view.eye, uAcc};
    }
    auto intensity = [&](double tau) {
        // Fade in just ahead of the camera (no hard cut under it), brighten the leading edge
        // while the route is being drawn.
        double near = std::clamp((tau - route.fromTau) / 0.35, 0.0, 1.0);
        near = near * near * (3.0 - 2.0 * near);
        double lead = route.toTau < path.totalTau() ? 1.6 * std::exp(-std::pow((route.toTau - tau) / 0.08, 2.0)) : 0.0;
        return float(route.opacity * near * (1.0 + lead));
    };
    auto vtx = [&](const DVec3& p, double u, double tau, float v) {
        vertices_.push_back({float(p.x), float(p.y), float(p.z), float(u), v, intensity(tau)});
    };
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const Edge& e0 = edges[i];
        const Edge& e1 = edges[i + 1];
        double t0 = pts[i].tau, t1 = pts[i + 1].tau;
        vtx(e0.l, e0.u, t0, -1), vtx(e0.r, e0.u, t0, 1), vtx(e1.l, e1.u, t1, -1);
        vtx(e0.r, e0.u, t0, 1), vtx(e1.r, e1.u, t1, 1), vtx(e1.l, e1.u, t1, -1);
    }

    auto& buf = ring_[ringIndex_];
    ringIndex_ = (ringIndex_ + 1) % kRingSize;
    size_t bytes = vertices_.size() * sizeof(Vertex);
    if (!buf || buf->size() < bytes)
        buf = device_.createBuffer({.size = std::max<size_t>(bytes * 2, 64 * 1024),
                                    .memory = rhi::MemoryUsage::CpuToGpu,
                                    .debugName = "ribbon vertices"});
    std::memcpy(buf->mapped(), vertices_.data(), bytes);

    RibbonUniforms u{};
    std::memcpy(u.viewProj.m, view.viewProj.m, sizeof u.viewProj.m);
    u.colorR = red, u.colorG = green, u.colorB = blue;
    u.time = time;

    cmd.beginRenderPass({.colorTarget = target, .load = rhi::LoadOp::Load, .label = "route ribbon"});
    cmd.setPipeline(pipeline_.get());
    cmd.setBuffer(rhi::ShaderStage::Vertex, kRibbonBufVertices, buf.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kRibbonBufUniforms, &u, sizeof u);
    cmd.setBytes(rhi::ShaderStage::Fragment, kRibbonBufUniforms, &u, sizeof u);
    cmd.draw(rhi::PrimitiveTopology::Triangle, uint32_t(vertices_.size()));
    cmd.endRenderPass();
}

}  // namespace sc
