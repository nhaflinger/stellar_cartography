#include "render/StarRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ShaderShared.h"
#include "render/PlanetRenderer.h"

namespace sc {

static_assert(sizeof(StarUniforms) == 128, "StarUniforms layout must match the shader");
static_assert(sizeof(TonemapUniforms) == 16, "TonemapUniforms layout must match the shader");

namespace {

// Granulation: a tileable 3D cellular (Worley) pattern, kCells x kCells x kCells convection cells
// in a kSize^3 texture. Each cell is a bright granule with its own brightness; the lanes where
// neighbouring cells meet (second-nearest minus nearest feature point small) are dark. Normalised
// to mean 0.5 and rms 0.2, so the shader's brightness is 1 + contrast * (t - 0.5) / 0.2. Mipmaps
// average the cells away as they shrink below a pixel.
constexpr int kGranSize = 128, kGranCells = 16;

uint32_t ihash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
float h01(uint32_t x) { return float(ihash(x)) / 4294967295.0f; }

std::vector<uint8_t> makeGranulation() {
    const int C = kGranCells, N = kGranSize;
    struct Pt { float x, y, z, b; };
    std::vector<Pt> pts(size_t(C * C * C));
    for (int k = 0; k < C; ++k)
        for (int j = 0; j < C; ++j)
            for (int i = 0; i < C; ++i) {
                uint32_t id = uint32_t((k * C + j) * C + i) * 4u;
                pts[size_t((k * C + j) * C + i)] = {float(i) + h01(id), float(j) + h01(id + 1), float(k) + h01(id + 2),
                                                    0.7f + 0.3f * h01(id + 3)};
            }
    std::vector<float> v(size_t(N) * N * N);
    const float scale = float(C) / float(N);
    for (int z = 0; z < N; ++z)
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                float px = (float(x) + 0.5f) * scale, py = (float(y) + 0.5f) * scale, pz = (float(z) + 0.5f) * scale;
                int cx = int(px), cy = int(py), cz = int(pz);
                float f1 = 1e9f, f2 = 1e9f, b1 = 1.0f;
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            int ix = cx + dx, iy = cy + dy, iz = cz + dz;
                            int wx = (ix + C) % C, wy = (iy + C) % C, wz = (iz + C) % C;  // wrap: tileable
                            const Pt& p = pts[size_t((wz * C + wy) * C + wx)];
                            float qx = p.x + float(ix - wx) - px, qy = p.y + float(iy - wy) - py, qz = p.z + float(iz - wz) - pz;
                            float d = qx * qx + qy * qy + qz * qz;
                            if (d < f1) f2 = f1, f1 = d, b1 = p.b;
                            else if (d < f2) f2 = d;
                        }
                float edge = std::sqrt(f2) - std::sqrt(f1);  // 0 on a lane, ~0.5 in a cell's centre
                float lane = std::clamp(edge / 0.28f, 0.0f, 1.0f);
                lane = lane * lane * (3.0f - 2.0f * lane);
                v[(size_t(z) * N + y) * N + x] = b1 * (0.35f + 0.65f * lane);
            }
    double sum = 0, sum2 = 0;
    for (float f : v) sum += f, sum2 += double(f) * f;
    const double mean = sum / double(v.size()), rms = std::sqrt(std::max(1e-12, sum2 / double(v.size()) - mean * mean));
    std::vector<uint8_t> out(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        float t = 0.5f + 0.2f * float((v[i] - mean) / rms);
        out[i] = uint8_t(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
    }
    return out;
}

}  // namespace

StarRenderer::StarRenderer(rhi::Device& device, rhi::PixelFormat outputFormat) : device_(device), bloom_(device) {
    {
        auto t0 = std::chrono::steady_clock::now();
        std::vector<uint8_t> gran = makeGranulation();
        granulation_ = device_.createTexture({.width = kGranSize,
                                              .height = kGranSize,
                                              .depth = kGranSize,
                                              .mipmapped = true,
                                              .format = rhi::PixelFormat::R8Unorm,
                                              .debugName = "granulation"});
        device_.uploadTexture(granulation_.get(), gran.data(), kGranSize);
        if (std::getenv("SC_FRAME_LOG"))
            std::fprintf(stderr, "granulation texture: %.0f ms\n",
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    starPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "starVertex",
        .fragmentEntry = "starFragment",
        .colorFormat = rhi::PixelFormat::RGBA16Float,
        .blend = rhi::BlendMode::Additive,
        .topology = rhi::PrimitiveTopology::Point,
        .debugName = "stars",
    });
    surfacePipeline_ = device_.createRenderPipeline({
        .vertexEntry = "surfaceVertex",
        .fragmentEntry = "surfaceFragment",
        .colorFormat = rhi::PixelFormat::RGBA16Float,
        .blend = rhi::BlendMode::PremultipliedAlpha,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "star surfaces",
    });
    skyPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "fullscreenVertex",
        .fragmentEntry = "skyFragment",
        .colorFormat = rhi::PixelFormat::RGBA16Float,
        .blend = rhi::BlendMode::Additive,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "sky dome",
    });
    tonemapPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "fullscreenVertex",
        .fragmentEntry = "tonemapFragment",
        .colorFormat = outputFormat,
        .blend = rhi::BlendMode::Opaque,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "tonemap",
    });
}

void StarRenderer::setSkyDome(const data::SkyDome& dome) {
    skyTex_.reset();
    if (dome.empty()) return;
    skyTex_ = device_.createTexture({.width = dome.width,
                                     .height = dome.height,
                                     .mipmapped = true,
                                     .format = rhi::PixelFormat::RGBA16Float,
                                     .debugName = "sky dome"});
    device_.uploadTexture(skyTex_.get(), dome.rgba.data(), size_t(dome.width) * 8);
    skyMagZero_ = dome.magZero;
}

void StarRenderer::setCatalog(const data::StarCatalog& catalog, uint32_t movingFirst) {
    const uint32_t total = static_cast<uint32_t>(catalog.stars.size());
    fixedCount_ = std::min(total, movingFirst);
    movingCount_ = total - fixedCount_;
    stars_.reset();
    for (auto& b : movingRing_) b.reset();
    moving_ = nullptr;
    if (fixedCount_ > 0)
        stars_ = device_.createBuffer({
            .size = fixedCount_ * sizeof(data::StarRecord),
            .memory = rhi::MemoryUsage::GpuOnly,
            .initialData = catalog.stars.data(),
            .debugName = "star records",
        });
    if (movingCount_ > 0) {
        for (auto& b : movingRing_)
            b = device_.createBuffer({.size = movingCount_ * sizeof(data::StarRecord),
                                      .memory = rhi::MemoryUsage::CpuToGpu,
                                      .debugName = "moving records"});
        updateMoving(catalog, {}, [&](uint32_t i) {
            const auto& s = catalog.stars[i];
            return DVec3{double(s.x), double(s.y), double(s.z)};
        });
    }
}

void StarRenderer::updateMoving(const data::StarCatalog& catalog, const DVec3& eye,
                                const std::function<DVec3(uint32_t)>& position) {
    if (movingCount_ == 0 || catalog.stars.size() != size_t(fixedCount_) + movingCount_) return;
    moving_ = movingRing_[movingRingIndex_].get();
    movingRingIndex_ = (movingRingIndex_ + 1) % movingRing_.size();
    auto* out = static_cast<data::StarRecord*>(moving_->mapped());
    for (uint32_t k = 0; k < movingCount_; ++k) {
        data::StarRecord r = catalog.stars[fixedCount_ + k];
        if (r.absMag < 90.0f) {  // hidden records keep their place
            const DVec3 rel = position(fixedCount_ + k) - eye;
            r.x = float(rel.x), r.y = float(rel.y), r.z = float(rel.z);
        }
        out[k] = r;
    }
}

void StarRenderer::ensureHdrTarget(uint32_t width, uint32_t height) {
    if (hdr_ && hdr_->width() == width && hdr_->height() == height) return;
    hdr_ = device_.createTexture({
        .width = width,
        .height = height,
        .format = rhi::PixelFormat::RGBA16Float,
        .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::ShaderRead,
        .debugName = "hdr accumulation",
    });
}

void StarRenderer::render(rhi::CommandList& cmd, const View& view, rhi::Texture* output, float magReferenceOffset,
                          const ResolvedStars* resolved, float timeSeconds) {
    ensureHdrTarget(output->width(), output->height());

    StarUniforms u{};
    std::memcpy(u.viewProj.m, view.viewProj.m, sizeof u.viewProj.m);
    // Two-float camera position: high part plus the remainder, for precision near stars.
    u.cameraPos = {float(view.eye.x), float(view.eye.y), float(view.eye.z), 0.0f};
    u.cameraPosLow = {float(view.eye.x - double(u.cameraPos.x)), float(view.eye.y - double(u.cameraPos.y)),
                      float(view.eye.z - double(u.cameraPos.z)), 0.0f};
    StarSuppressList noSuppress{};
    const StarSuppressList& sup = resolved ? resolved->suppress() : noSuppress;
    u.magReference = settings.magReference + magReferenceOffset;
    u.exposure = settings.exposure;
    u.pointSizeMin = settings.pointSizeMin * view.pixelScale;
    u.pointSizeMax = settings.pointSizeMax * view.pixelScale;
    u.fluxCutoff = settings.fluxCutoff;
    u.saturation = settings.saturation;

    cmd.beginRenderPass({.colorTarget = hdr_.get(), .load = rhi::LoadOp::Clear, .clear = {0, 0, 0, 0}, .label = "stars and surfaces"});
    if (settings.skyDome && skyTex_) {
        // Photometry as the star points': a point of flux F holds F x pi size^2 / 24 of light (see
        // starPointEnergy), so a pixel holds its solid angle's flux times the same factor.
        SkyUniforms k{};
        const double th = std::tan(0.5 * double(view.fovY)), ta = th * double(view.width) / double(view.height);
        const double cx[4] = {-1, 1, -1, 1}, cy[4] = {-1, -1, 1, 1};
        for (int i = 0; i < 4; ++i) {
            const DVec3 r = view.forward + view.right * (cx[i] * ta) + view.up * (cy[i] * th);
            k.rayCorner[i] = {float(r.x), float(r.y), float(r.z), 0.0f};
        }
        k.eye = {float(view.eye.x), float(view.eye.y), float(view.eye.z), settings.skyRadiusPc};
        const float pixelArcsec = view.fovY / float(output->height()) * 206264.8f;
        const float size = settings.pointSizeMin * view.pixelScale;
        k.scale = std::pow(10.0f, -0.4f * (skyMagZero_ - u.magReference)) * settings.exposure * pixelArcsec * pixelArcsec *
                  3.14159265f * size * size / 24.0f * settings.skyStrength;
        k.saturation = settings.saturation;
        k.viewportWidth = float(output->width());
        k.viewportHeight = float(output->height());
        cmd.setPipeline(skyPipeline_.get());
        cmd.setBytes(rhi::ShaderStage::Fragment, 0, &k, sizeof k);
        cmd.setTexture(rhi::ShaderStage::Fragment, 0, skyTex_.get());
        cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    }
    if (stars_) {
        cmd.setPipeline(starPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, stars_.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &u, sizeof u);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufSuppress, &sup, sizeof sup);
        cmd.draw(rhi::PrimitiveTopology::Point, fixedCount_);
    }
    if (moving_) {  // second batch: vertex_id runs on from the fixed records, so it is still the catalogue index
        u.recordBase = fixedCount_;
        u.cameraPos = u.cameraPosLow = {0.0f, 0.0f, 0.0f, 0.0f};  // the moving records are eye-relative
        cmd.setPipeline(starPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, moving_);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &u, sizeof u);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufSuppress, &sup, sizeof sup);
        cmd.draw(rhi::PrimitiveTopology::Point, movingCount_, fixedCount_);
    }
    if (resolved && !resolved->instances().empty()) {
        const auto& inst = resolved->instances();
        auto& buf = surfaceRing_[surfaceRingIndex_];
        surfaceRingIndex_ = (surfaceRingIndex_ + 1) % surfaceRing_.size();
        size_t bytes = inst.size() * sizeof(SurfaceInstance);
        if (!buf || buf->size() < bytes)
            buf = device_.createBuffer({.size = SC_MAX_RESOLVED * sizeof(SurfaceInstance),
                                        .memory = rhi::MemoryUsage::CpuToGpu,
                                        .debugName = "surface instances"});
        std::memcpy(buf->mapped(), inst.data(), bytes);
        SurfaceUniforms su{};
        std::memcpy(su.viewProj.m, view.viewProj.m, sizeof su.viewProj.m);
        su.pixelAngle = view.fovY / float(output->height());
        su.time = timeSeconds;
        su.days = float(resolved->days());
        cmd.setPipeline(surfacePipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kSurfBufInstances, buf.get());
        cmd.setBuffer(rhi::ShaderStage::Fragment, kSurfBufInstances, buf.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kSurfBufUniforms, &su, sizeof su);
        cmd.setBytes(rhi::ShaderStage::Fragment, kSurfBufUniforms, &su, sizeof su);
        cmd.setTexture(rhi::ShaderStage::Fragment, 0, granulation_.get());
        cmd.draw(rhi::PrimitiveTopology::Triangle, 6, 0, uint32_t(inst.size()));
    }
    if (planets && planets->needsDepth()) {
        // Shape models are depth-tested: a second pass over the same target, with a depth buffer.
        cmd.endRenderPass();
        if (!depth_ || depth_->width() != hdr_->width() || depth_->height() != hdr_->height())
            depth_ = device_.createTexture({.width = hdr_->width(),
                                            .height = hdr_->height(),
                                            .format = rhi::PixelFormat::Depth32Float,
                                            .usage = rhi::TextureUsage::RenderTarget,
                                            .debugName = "body depth"});
        cmd.beginRenderPass({.colorTarget = hdr_.get(), .load = rhi::LoadOp::Load, .depthTarget = depth_.get(), .label = "bodies"});
        planets->draw(cmd, view);
    } else if (planets) {
        planets->draw(cmd, view);
    }
    cmd.endRenderPass();

    bloom_.falloff = settings.bloomFalloff;
    bloom_.threshold = settings.bloomThreshold;
    if (settings.bloom) bloom_.apply(cmd, hdr_.get(), resolved ? &resolved->bloomDisks() : nullptr);

    rhi::Texture* bloomTex = bloom_.result() ? bloom_.result() : hdr_.get();
    TonemapUniforms t{settings.displayExposure, settings.bloom && bloom_.result() ? settings.bloomStrength : 0.0f,
                      float(output->width()), float(output->height())};
    cmd.beginRenderPass({.colorTarget = output, .load = rhi::LoadOp::DontCare, .label = "tonemap"});
    cmd.setPipeline(tonemapPipeline_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 0, hdr_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 1, bloomTex);
    cmd.setBytes(rhi::ShaderStage::Fragment, 0, &t, sizeof t);
    cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    cmd.endRenderPass();
}

}  // namespace sc
