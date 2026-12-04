#include "render/PlanetRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "platform/Platform.h"

namespace sc {

namespace {

constexpr float kMinDiskPixels = 1.5f;   // a disk starts to show (as for stars)
constexpr float kFullDiskPixels = 3.0f;  // fully a disk; the point has faded out
constexpr float kLoadMapPixels = 6.0f;   // start loading the body's maps
constexpr float kMaxRadiance = 2.5f;     // with albedos below ~0.8, stays under the bloom threshold

float smoothstepf(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

sc_float4 f4(const DVec3& v, float w) { return {float(v.x), float(v.y), float(v.z), w}; }

// Reads a shape model (OBJ: "v x y z" in km, "f i j k" 1-based, outward winding), scales it to
// the body's mean radius and gives it area-weighted smooth normals.
bool readObj(const std::string& path, double radiusKm, std::vector<BodyMeshVertex>& verts, std::vector<uint32_t>& idx,
             float& reach) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    const double k = 1.0 / radiusKm;
    while (std::getline(f, line)) {
        if (line.size() < 2 || line[1] != ' ') continue;
        std::istringstream s(line.substr(2));
        if (line[0] == 'v') {
            double x, y, z;
            if (s >> x >> y >> z) verts.push_back({float(x * k), float(y * k), float(z * k), 0, 0, 0});
        } else if (line[0] == 'f') {
            uint32_t a, b, c;
            if (s >> a >> b >> c && a >= 1 && b >= 1 && c >= 1) idx.insert(idx.end(), {a - 1, b - 1, c - 1});
        }
    }
    if (verts.empty() || idx.empty()) return false;
    for (uint32_t i : idx)
        if (i >= verts.size()) return false;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        BodyMeshVertex &a = verts[idx[t]], &b = verts[idx[t + 1]], &c = verts[idx[t + 2]];
        const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
        const float vx = c.px - a.px, vy = c.py - a.py, vz = c.pz - a.pz;
        const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;  // twice the area
        for (BodyMeshVertex* v : {&a, &b, &c}) v->nx += nx, v->ny += ny, v->nz += nz;
    }
    reach = 0;
    for (auto& v : verts) {
        const float n = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
        if (n > 0) v.nx /= n, v.ny /= n, v.nz /= n;
        reach = std::max(reach, std::sqrt(v.px * v.px + v.py * v.py + v.pz * v.pz));
    }
    return true;
}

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
    pipelineDepth_ = device_.createRenderPipeline({
        .vertexEntry = "planetVertex",
        .fragmentEntry = "planetFragment",
        .colorFormat = hdrFormat,
        .blend = rhi::BlendMode::PremultipliedAlpha,
        .topology = rhi::PrimitiveTopology::Triangle,
        .depthFormat = rhi::PixelFormat::Depth32Float,
        .debugName = "planets (depth pass)",
    });
    meshPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "bodyMeshVertex",
        .fragmentEntry = "bodyMeshFragment",
        .colorFormat = hdrFormat,
        .blend = rhi::BlendMode::PremultipliedAlpha,
        .topology = rhi::PrimitiveTopology::Triangle,
        .depthFormat = rhi::PixelFormat::Depth32Float,
        .depthTest = true,
        .depthWrite = true,
        .debugName = "body meshes",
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

const PlanetRenderer::Mesh* PlanetRenderer::mesh(const std::string& file, double radiusKm) {
    if (file.empty() || !bodies_ || !(radiusKm > 0)) return nullptr;
    auto [it, fresh] = meshes_.try_emplace(file);
    Mesh& m = it->second;
    if (fresh) {
        const std::string path = bodies_->system().shapePath(file);
        m.pending = std::async(std::launch::async, [path, radiusKm] {
            MeshData md;
            if (!readObj(path, radiusKm, md.vertices, md.indices, md.reach)) md.vertices.clear();
            return md;
        });
        return nullptr;
    }
    if (!m.vertices && !m.failed && m.pending.valid() &&
        m.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        MeshData md = m.pending.get();
        if (md.vertices.empty()) {
            m.failed = true;
            std::fprintf(stderr, "warning: could not load shape model %s\n", file.c_str());
        } else {
            m.vertices = device_.createBuffer({.size = md.vertices.size() * sizeof(BodyMeshVertex),
                                               .initialData = md.vertices.data(), .debugName = file});
            m.indices = device_.createBuffer({.size = md.indices.size() * sizeof(uint32_t),
                                              .initialData = md.indices.data(), .debugName = file + " indices"});
            m.indexCount = uint32_t(md.indices.size());
            m.reach = md.reach;
        }
    }
    return m.vertices ? &m : nullptr;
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
    meshDraws_ = 0;
    if (bodies.empty() || view.height == 0) return;
    const double pixelAngle = double(view.fovY) / double(view.height);

    for (size_t k = 0; k < bodies.count(); ++k) {
        const uint32_t rec = bodies.recordOf(int(k));
        const double r = bodies.radiusPc(rec);
        if (!bodies.active(rec)) continue;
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
        if (!bodies.active(rec)) continue;  // already hidden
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
        // Light from the Sun, or an exoplanet's star (posAu is relative to it): the eased
        // distance law in terms of the flux, L / r^2, capped so a lit body never blooms.
        const DVec3 toSun = -b.posAu;
        const double rAu = std::max(length(toSun), 1e-6);
        const double flux = b.lightLsun / (rAu * rAu);
        in.sunDir = f4(toSun / rAu, std::min(kMaxRadiance, sunlitRadiance * float(std::pow(flux, 0.5 * double(distanceExponent)))));

        const bool wantMaps = e.diskPixels > kLoadMapPixels;
        rhi::Texture* day = wantMaps ? texture(b.texture) : nullptr;
        rhi::Texture* night = wantMaps ? texture(b.nightTexture) : nullptr;
        rhi::Texture* cloud = wantMaps ? texture(b.cloudTexture) : nullptr;
        rhi::Texture* ring = !b.ringTexture.empty() ? texture(b.ringTexture) : nullptr;
        uint32_t flags = 0;
        if (day) flags |= kPlanetTexture;
        if (night) flags |= b.glow > 0 ? kPlanetGlow : kPlanetNight;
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
        // A shape model, once loaded, replaces the ellipsoid.
        const Mesh* shape = wantMaps ? mesh(b.shapeFile, radiusKm) : nullptr;
        if (shape) longest = shape->reach;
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
        if (b.planet) {
            // An exoplanet: its own shade of its style, in its star's light (the star's hue, softened).
            const auto& hs = catalog.stars[size_t(b.host)];
            float light[3] = {srgbToLinear(hs.r / 255.0f), srgbToLinear(hs.g / 255.0f), srgbToLinear(hs.b / 255.0f)};
            const float peak = std::max({light[0], light[1], light[2], 1e-3f});
            float shade[3];
            for (int c = 0; c < 3; ++c) shade[c] = b.tint[c] * (0.4f + 0.6f * light[c] / peak);
            if (day) {
                flags |= kPlanetTint;
                in.color = {shade[0], shade[1], shade[2], b.atmo[3]};
            } else {
                in.color = {in.color.x * shade[0], in.color.y * shade[1], in.color.z * shade[2], b.atmo[3]};
            }
        }
        in.atmo = {b.atmo[0], b.atmo[1], b.atmo[2], halo};
        in.ring = {hasRings ? float(b.ringInnerKm / radiusKm) : 0.0f, hasRings ? float(b.ringOuterKm / radiusKm) : 0.0f,
                   nightLights, b.glow};
        // The body's star (the Sun) hides bodies behind it.
        const DVec3 S = (bodies.lightPc(e.record) - view.eye) / R;
        in.occluder = f4(S, float(b.lightRadiusKm / data::kAuKm * data::kAuPc / R));

        // Depth for a mesh: distance from the eye across the body, mapped into its slice below.
        in.depth = {0.0f, 0.0f, float(std::max(d - longest, 0.0)), float(1.0 / (2.0 * longest))};
        if (shape) ++meshDraws_;
        Draw dr{in,
                {day ? day : white_.get(), night ? night : white_.get(), cloud ? cloud : white_.get(),
                 ring ? ring : white_.get()},
                shape};
        draws_.push_back(dr);
    }
    // Depth slices: each mesh its own share of the range, the nearest at the front, so a mesh
    // hides its own far side but never a nearer body (the draw order decides between bodies).
    if (meshDraws_ > 0) {
        const float size = 0.999f / float(meshDraws_);
        int slot = meshDraws_;  // draws_ run far to near: the first mesh gets the farthest slice
        for (Draw& dr : draws_)
            if (dr.mesh) {
                --slot;
                dr.inst.depth.x = float(slot) * size;
                dr.inst.depth.y = size;
            }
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
    const bool depth = needsDepth();
    rhi::RenderPipeline* sphere = depth ? pipelineDepth_.get() : pipeline_.get();
    const rhi::RenderPipeline* bound = nullptr;
    for (const Draw& d : draws_) {
        rhi::RenderPipeline* p = d.mesh ? meshPipeline_.get() : sphere;
        if (p != bound) {
            cmd.setPipeline(p);
            cmd.setBytes(rhi::ShaderStage::Vertex, kPlanetBufUniforms, &u, sizeof u);
            cmd.setBytes(rhi::ShaderStage::Fragment, kPlanetBufUniforms, &u, sizeof u);
            bound = p;
        }
        cmd.setBytes(rhi::ShaderStage::Vertex, kPlanetBufInstance, &d.inst, sizeof d.inst);
        cmd.setBytes(rhi::ShaderStage::Fragment, kPlanetBufInstance, &d.inst, sizeof d.inst);
        for (int t = 0; t < 4; ++t) cmd.setTexture(rhi::ShaderStage::Fragment, uint32_t(t), d.tex[t]);
        if (d.mesh) {
            cmd.setBuffer(rhi::ShaderStage::Vertex, kPlanetBufMesh, d.mesh->vertices.get());
            cmd.drawIndexed(rhi::PrimitiveTopology::Triangle, d.mesh->indexCount, d.mesh->indices.get());
        } else {
            cmd.draw(rhi::PrimitiveTopology::Triangle, 6);
        }
    }
}

}  // namespace sc
