#include "render/PlanetRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "platform/Platform.h"

namespace sc {

namespace {

constexpr float kMinDiskPixels = 1.5f;   // a disk starts to show (as for stars)
constexpr float kFullDiskPixels = 3.0f;  // fully a disk; the point has faded out
constexpr float kLoadMapPixels = 6.0f;   // start loading the body's maps
constexpr double kSunRadiusPc = data::kSolarRadiusPc;

float smoothstepf(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

sc_float4 f4(const DVec3& v, float w) { return {float(v.x), float(v.y), float(v.z), w}; }

}  // namespace

PlanetRenderer::PlanetRenderer(rhi::Device& device, rhi::PixelFormat hdrFormat) : device_(device) {
    pipeline_ = device_.createRenderPipeline({
        .vertexEntry = "planetVertex",
        .fragmentEntry = "planetFragment",
        .colorFormat = hdrFormat,
        .blend = rhi::BlendMode::PremultipliedAlpha,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "planets",
    });
    white_ = device_.createTexture({.width = 1, .height = 1, .format = rhi::PixelFormat::BGRA8Unorm_sRGB, .debugName = "white"});
    const uint8_t px[4] = {255, 255, 255, 255};
    device_.uploadTexture(white_.get(), px, 4);
}

rhi::Texture* PlanetRenderer::texture(const std::string& file) {
    if (file.empty() || !bodies_) return nullptr;
    auto [it, fresh] = textures_.try_emplace(file);
    Tex& t = it->second;
    if (fresh) {
        const std::string path = bodies_->system().texturePath(file);
        t.pending = std::async(std::launch::async, [path] {
            Image im;
            if (!platform::loadImage(path, im.width, im.height, im.bgra)) im.bgra.clear();
            return im;
        });
        return nullptr;
    }
    if (!t.texture && !t.failed && t.pending.valid() &&
        t.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Image im = t.pending.get();
        if (im.bgra.empty()) {
            t.failed = true;
            std::fprintf(stderr, "warning: could not load %s\n", file.c_str());
        } else {
            t.texture = device_.createTexture({.width = im.width, .height = im.height, .mipmapped = true,
                                               .format = rhi::PixelFormat::BGRA8Unorm_sRGB, .debugName = file});
            device_.uploadTexture(t.texture.get(), im.bgra.data(), size_t(im.width) * 4);
        }
    }
    return t.texture.get();
}

float PlanetRenderer::diskPixels(uint32_t record) const {
    for (const auto& e : entries_)
        if (e.record == record) return e.diskPixels;
    return 0.0f;
}

bool PlanetRenderer::occludes(const DVec3& rel, uint32_t except) const {
    const double dist = length(rel);
    if (dist <= 0) return false;
    const DVec3 u = rel / dist;
    for (const auto& e : entries_) {
        if (e.record == except || e.distancePc >= dist || e.diskPixels < kFullDiskPixels) continue;
        const double t = dot(e.rel, u);
        if (t <= 0) continue;
        const DVec3 closest = e.rel - u * t;
        if (dot(closest, closest) < e.radiusPc * e.radiusPc) return true;
    }
    return false;
}

void PlanetRenderer::prepare(const View& view, const SolarBodies& bodies, data::StarCatalog& catalog) {
    bodies_ = &bodies;
    entries_.clear();
    draws_.clear();
    if (bodies.empty() || view.height == 0) return;
    const double pixelAngle = double(view.fovY) / double(view.height);

    for (size_t k = 0; k < bodies.count(); ++k) {
        const uint32_t rec = bodies.recordOf(int(k));
        const double r = bodies.radiusPc(rec);
        const DVec3 rel = bodies.positionPc(rec) - view.eye;
        const double d = length(rel);
        if (d <= r * 1.0001) continue;
        const float px = float(std::asin(std::min(r / d, 1.0)) / pixelAngle);
        if (px < kMinDiskPixels) continue;
        entries_.push_back({rec, r, d, px, rel});
    }
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.distancePc < b.distancePc; });
    if (entries_.size() > SC_MAX_PLANETS) entries_.resize(SC_MAX_PLANETS);

    // Points: fade out as the disk comes in; hidden behind a nearer disk.
    for (size_t k = 0; k < bodies.count(); ++k) {
        const uint32_t rec = bodies.recordOf(int(k));
        auto& s = catalog.stars[rec];
        float keep = 1.0f - smoothstepf(kMinDiskPixels, kFullDiskPixels, diskPixels(rec));
        if (keep > 0 && occludes(bodies.positionPc(rec) - view.eye, rec)) keep = 0;
        s.absMag = keep <= 0 ? 99.0f : s.absMag - 2.5f * std::log10(keep);
    }

    // Instances, far to near (painter's order).
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        const Entry& e = *it;
        const data::Body& b = bodies.body(e.record);
        const double R = e.radiusPc;
        PlanetInstance in{};
        const DVec3 C = e.rel / R;
        const double d = length(C);
        in.center = f4(C, float(R));
        const DVec3 toSun = -b.posAu;
        const double rAu = std::max(length(toSun), 1e-6);
        in.sunDir = f4(toSun / rAu, sunlitRadiance * float(std::pow(1.0 / rAu, double(distanceExponent))));

        const bool wantMaps = e.diskPixels > kLoadMapPixels;
        rhi::Texture* day = wantMaps ? texture(b.texture) : nullptr;
        rhi::Texture* night = wantMaps ? texture(b.nightTexture) : nullptr;
        rhi::Texture* cloud = wantMaps ? texture(b.cloudTexture) : nullptr;
        rhi::Texture* ring = !b.ringTexture.empty() ? texture(b.ringTexture) : nullptr;
        uint32_t flags = 0;
        if (day) flags |= kPlanetTexture;
        if (night) flags |= kPlanetNight;
        if (cloud) flags |= kPlanetClouds;
        const double radiusKm = std::isnan(b.radiusKm) ? 1.0 : b.radiusKm;
        const bool hasRings = ring && !std::isnan(b.ringOuterKm);
        if (hasRings) flags |= kPlanetRings;

        // Halo thickness: Titan's haze is deep; other atmospheres are thin shells.
        const float halo = b.id == "titan" ? 0.1f : 0.025f;
        // A triaxial body (Haumea): drawn as an ellipsoid with these semi-axes, in mean radii.
        double longest = 1.0;
        if (b.ellipsoid()) {
            flags |= kPlanetEllipsoid;
            const double k = 1.0 / radiusKm;
            in.shape = {float(b.shapeKm[0] * k), float(b.shapeKm[1] * k), float(b.shapeKm[2] * k), 0.0f};
            longest = std::max({b.shapeKm[0], b.shapeKm[1], b.shapeKm[2]}) * k;
        }
        const double reach = hasRings ? b.ringOuterKm / radiusKm : longest + (b.atmo[3] > 0 ? halo : 0.0);
        if (d < reach * 1.05) flags |= kPlanetFullscreen;
        // Quad half-size: the outline of a sphere of radius `reach` seen from distance d, plus a pixel.
        const double q = reach * d / std::sqrt(std::max(d * d - reach * reach, 1e-12)) + 2.0 * d * pixelAngle;

        const DVec3 ax = b.orientation.column(0), ay = b.orientation.column(1), az = b.orientation.column(2);
        const float fade = smoothstepf(kMinDiskPixels, kFullDiskPixels, e.diskPixels);
        in.axisX = f4(ax, float(q));
        in.axisY = f4(ay, fade);
        in.axisZ = f4(az, float(flags));
        in.color = {srgbToLinear(b.color.r / 255.0f), srgbToLinear(b.color.g / 255.0f), srgbToLinear(b.color.b / 255.0f), b.atmo[3]};
        in.atmo = {b.atmo[0], b.atmo[1], b.atmo[2], halo};
        in.ring = {hasRings ? float(b.ringInnerKm / radiusKm) : 0.0f, hasRings ? float(b.ringOuterKm / radiusKm) : 0.0f,
                   nightLights, 0.0f};
        // The Sun hides bodies behind it.
        const DVec3 S = -view.eye / R;
        in.occluder = f4(S, float(kSunRadiusPc / R));

        Draw dr{in, {day ? day : white_.get(), night ? night : white_.get(), cloud ? cloud : white_.get(),
                     ring ? ring : white_.get()}};
        draws_.push_back(dr);
    }
}

void PlanetRenderer::draw(rhi::CommandList& cmd, const View& view) const {
    if (draws_.empty()) return;
    PlanetUniforms u{};
    std::memcpy(u.viewProj.m, view.viewProj.m, sizeof u.viewProj.m);
    const double th = std::tan(0.5 * double(view.fovY)), ta = th * double(view.width) / double(view.height);
    const double cx[4] = {-1, 1, -1, 1}, cy[4] = {-1, -1, 1, 1};
    for (int k = 0; k < 4; ++k) u.rayCorner[k] = f4(view.forward + view.right * (cx[k] * ta) + view.up * (cy[k] * th), 0.0f);
    u.pixelAngle = view.fovY / float(view.height);
    cmd.setPipeline(pipeline_.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kPlanetBufUniforms, &u, sizeof u);
    cmd.setBytes(rhi::ShaderStage::Fragment, kPlanetBufUniforms, &u, sizeof u);
    for (const Draw& d : draws_) {
        cmd.setBytes(rhi::ShaderStage::Vertex, kPlanetBufInstance, &d.inst, sizeof d.inst);
        cmd.setBytes(rhi::ShaderStage::Fragment, kPlanetBufInstance, &d.inst, sizeof d.inst);
        for (int t = 0; t < 4; ++t) cmd.setTexture(rhi::ShaderStage::Fragment, uint32_t(t), d.tex[t]);
        cmd.draw(rhi::PrimitiveTopology::Triangle, 6);
    }
}

}  // namespace sc
