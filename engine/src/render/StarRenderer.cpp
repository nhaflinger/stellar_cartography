#include "render/StarRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

#include "ShaderShared.h"
#include "platform/Platform.h"
#include "render/PlanetRenderer.h"

namespace sc {

static_assert(sizeof(StarUniforms) == 160, "StarUniforms layout must match the shader");
// Gaia's field stars' vertex_id runs from here, beyond any catalogue index, so no suppression applies.
static constexpr uint32_t kFieldBase = 1u << 30;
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

StarRenderer::StarRenderer(rhi::Device& device, rhi::PixelFormat outputFormat)
    : device_(device), bloom_(device), lens_(std::make_unique<BlackHoleLens>(device)) {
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
    fieldGlowPipeline_ = device_.createRenderPipeline({.vertexEntry = "fieldGlowVertex",
                                                       .fragmentEntry = "fieldGlowFragment",
                                                       .colorFormat = rhi::PixelFormat::RGBA16Float,
                                                       .blend = rhi::BlendMode::Additive,
                                                       .topology = rhi::PrimitiveTopology::Point,
                                                       .debugName = "Gaia faint stars into the glow"});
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
    nebulaPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "nebulaVertex",
        .fragmentEntry = "nebulaFragment",
        .colorFormat = rhi::PixelFormat::RGBA16Float,
        .blend = rhi::BlendMode::Occlude,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "nebula cards",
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
    std::copy(dome.emission, dome.emission + 3, skyEmission_);
}

void StarRenderer::setNebulae(const data::Nebulae& nebulae, const std::string& buildDir) {
    cards_.clear();
    std::vector<const data::Nebula*> todo;
    for (const data::Nebula& n : nebulae.all())
        if (!n.texture.empty()) todo.push_back(&n);  // no texture: a dark cloud, nothing to draw
    // The images are large (4096 px and up): decoding them one after another is most of the
    // start-up time. They are decoded in parallel, a batch at a time (so only a batch's pixels
    // are held at once), and uploaded here in order.
    struct Decoded {
        bool ok = false;
        uint32_t w = 0, h = 0;
        std::vector<uint8_t> bgra;
    };
    const size_t batch = std::max(2u, std::min(8u, std::thread::hardware_concurrency()));
    for (size_t first = 0; first < todo.size(); first += batch) {
        std::vector<std::future<Decoded>> jobs;
        for (size_t i = first; i < std::min(todo.size(), first + batch); ++i)
            jobs.push_back(std::async(std::launch::async, [path = buildDir + "textures/" + todo[i]->texture] {
                Decoded d;
                d.ok = platform::loadImage(path, d.w, d.h, d.bgra);
                return d;
            }));
        for (size_t j = 0; j < jobs.size(); ++j) {
            const data::Nebula& n = *todo[first + j];
            Decoded d = jobs[j].get();
            if (!d.ok) {
                std::fprintf(stderr, "nebula %s: cannot read textures/%s\n", n.id.c_str(), n.texture.c_str());
                continue;
            }
            auto tex = device_.createTexture({.width = d.w,
                                              .height = d.h,
                                              .mipmapped = true,
                                              .format = rhi::PixelFormat::BGRA8Unorm_sRGB,
                                              .debugName = "nebula " + n.id});
            device_.uploadTexture(tex.get(), d.bgra.data(), size_t(d.w) * 4);
            cards_.push_back({&n, std::move(tex)});
        }
    }
}

float StarRenderer::nebulaFade(const data::Nebula& n, const DVec3& eye) {
    const DVec3 to = n.center - eye;
    const double d = length(to);
    if (!(d > 0)) return 0.0f;
    const double c = dot(to / d, n.normal);  // 1: looking along Earth's line of sight
    const double t = std::clamp((c - std::cos(40.0 * kPi / 180.0)) / (std::cos(25.0 * kPi / 180.0) - std::cos(40.0 * kPi / 180.0)), 0.0, 1.0);
    return float(t * t * (3.0 - 2.0 * t));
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

void StarRenderer::setFieldStars(const data::StarCatalog& field) {
    fieldCount_ = static_cast<uint32_t>(field.stars.size());
    field_.reset();
    if (fieldCount_ > 0)
        field_ = device_.createBuffer({.size = fieldCount_ * sizeof(data::StarRecord),
                                       .memory = rhi::MemoryUsage::GpuOnly,
                                       .initialData = field.stars.data(),
                                       .debugName = "field star records"});
}

void StarRenderer::setStarTree(const data::StarTree& tree) {
    tree_.reset();
    if (!tree.empty()) tree_ = std::make_unique<StarTreeStream>(device_, tree);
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

float StarRenderer::treeGlowWeightAt(const View& view) const {
    if (!tree_ || !settings.starTree) return 0.0f;
    const float eyeFromSun = float(length(view.eye));
    const float t = std::clamp((eyeFromSun - settings.treeGlowFrom) / std::max(settings.treeGlowTo - settings.treeGlowFrom, 1.0f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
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
    // The catalogue's star points follow the auto-gain (magReferenceOffset; Gaia's G < 12 points
    // do not, see below), and every star point the photographic look's gain (as a long exposure brightens its stars with its glow).
    const float photoMag = settings.skyPhoto ? 2.5f * std::log10(std::max(settings.skyPhotoGain, 1e-3f)) : 0.0f;
    u.magReference = settings.magReference + magReferenceOffset + photoMag;
    u.exposure = settings.exposure;
    u.pointSizeMin = settings.pointSizeMin * view.pixelScale;
    u.pointSizeMax = settings.pointSizeMax * view.pixelScale;
    u.fluxCutoff = settings.fluxCutoff;
    u.saturation = settings.saturation;

    // Surface brightness to light, as the star points': a point of flux F holds F x pi size^2 / 24
    // of light (see starPointEnergy), so a pixel holds its solid angle's flux times the same
    // factor. Per unit of the dome's (and the nebula cards') values, 10^(-0.4 (S - magZero)).
    // Pixels are taken at the normal field's size (View::photometryFovY), so magnifying keeps it.
    const float pixelArcsec = view.photometryFovY / float(output->height()) * 206264.8f;
    const float pointSize = settings.pointSizeMin * view.pixelScale;
    // The nebula cards (and, without the star tree, the dome) are at a fixed exposure: the
    // auto-gain (magReferenceOffset) only lifts the stars, so the backdrop does not brighten as the
    // camera pulls back.
    const float skyMagReference = settings.magReference;
    const float surfaceScale = std::pow(10.0f, -0.4f * (skyMagZero_ - skyMagReference)) * settings.exposure *
                               pixelArcsec * pixelArcsec * 3.14159265f * pointSize * pointSize / 24.0f;
    lastSurfaceScale_ = surfaceScale;

    // The star tree: its faint stars' light goes into a half-size glow target first, which the sky
    // pass adds to the hydrogen glow (and gives the photographic look, as it did the dome's
    // starlight). One exposure for all the stars: the tree's, its glow included, take the star
    // points' magnitude reference, auto-gain and photographic gain alike.
    const bool treeOn = tree_ && settings.starTree;
    const float treeGlowWeight = treeGlowWeightAt(view);  // 0 at home: the dome
    const bool treeGlow = treeOn && settings.skyDome && treeGlowWeight > 0.0f;
    const float photoGain = settings.skyPhoto ? settings.skyPhotoGain : 1.0f;
    const float autoFactor = std::pow(10.0f, 0.4f * magReferenceOffset);
    if (treeOn) {
        StarTreePhotometry ph;
        ph.magReference = u.magReference;
        ph.exposure = u.exposure;
        ph.pointSize = u.pointSizeMin;
        ph.fluxCutoff = std::max(u.fluxCutoff, settings.treeStarFlux);
        ph.starSaturation = u.saturation;
        ph.glowSaturation = settings.skySaturation;
        tree_->prepare(view, ph);
    }
    constexpr uint32_t kBlobScale = 8, kPointScale = 2;
    constexpr float kPointLevel = 2.0f;  // read at 1/4 of its size: the faint points smoothed as the blobs' target
    if (treeGlow) {
        auto target = [&](std::unique_ptr<rhi::Texture>& t, uint32_t scale, bool mips, const char* name) {
            const uint32_t w = (output->width() + scale - 1) / scale, h = (output->height() + scale - 1) / scale;
            if (!t || t->width() != w || t->height() != h)
                t = device_.createTexture({.width = w,
                                           .height = h,
                                           .mipmapped = mips,
                                           .format = rhi::PixelFormat::RGBA16Float,
                                           .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::ShaderRead,
                                           .debugName = name});
        };
        target(glow_, kBlobScale, false, "star tree glow (subtrees)");
        target(glowPoints_, kPointScale, true, "star tree glow (faint points)");
        cmd.beginRenderPass({.colorTarget = glow_.get(), .load = rhi::LoadOp::Clear, .clear = {0, 0, 0, 0}, .label = "star tree glow (subtrees)"});
        tree_->drawGlowBlobs(cmd, glow_->width(), glow_->height(), float(kBlobScale));
        cmd.endRenderPass();
        cmd.beginRenderPass({.colorTarget = glowPoints_.get(), .load = rhi::LoadOp::Clear, .clear = {0, 0, 0, 0}, .label = "star tree glow (faint points)"});
        tree_->drawGlowPoints(cmd, glowPoints_->width(), glowPoints_->height(), float(kPointScale));
        if (field_ && settings.fieldStars && !settings.fieldTint) {
            // Gaia's G < 12 layer: its faint stars cross-fade from points (below) into this glow as
            // the tree's glow fades in (the composite weighs this target by treeGlowWeight).
            StarUniforms f = u;
            f.recordBase = kFieldBase;
            f.faintFlux = settings.treeStarFlux;
            f.glowEnergy = 3.14159265f * u.pointSizeMin * u.pointSizeMin / 24.0f / float(kPointScale * kPointScale);
            f.glowSaturation = settings.skySaturation;
            // A sample of them (every 8th, with 8 times its light): so crowded, they are smooth
            // anyway, and blending millions of single pixels into a small patch is slow.
            f.glowStride = 8;
            cmd.setPipeline(fieldGlowPipeline_.get());
            cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, field_.get());
            cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &f, sizeof f);
            cmd.draw(rhi::PrimitiveTopology::Point, fieldCount_ / f.glowStride, kFieldBase);
        }
        cmd.endRenderPass();
        cmd.generateMipmaps(glowPoints_.get());
    }
    if (!blackTex_) {
        const uint16_t zero[4] = {};
        blackTex_ = device_.createTexture({.width = 1, .height = 1, .format = rhi::PixelFormat::RGBA16Float, .debugName = "black"});
        device_.uploadTexture(blackTex_.get(), zero, sizeof zero);
    }

    cmd.beginRenderPass({.colorTarget = hdr_.get(), .load = rhi::LoadOp::Clear, .clear = {0, 0, 0, 0}, .label = "stars and surfaces"});
    SkyUniforms k{};  // also the lens pass's, for light from off screen
    if (settings.skyDome && (skyTex_ || treeGlow)) {
        const double th = std::tan(0.5 * double(view.fovY)), ta = th * double(view.width) / double(view.height);
        const double cx[4] = {-1, 1, -1, 1}, cy[4] = {-1, -1, 1, 1};
        for (int i = 0; i < 4; ++i) {
            const DVec3 r = view.forward + view.right * (cx[i] * ta) + view.up * (cy[i] * th);
            k.rayCorner[i] = {float(r.x), float(r.y), float(r.z), 0.0f};
        }
        // The dome's sphere grows with the eye's distance from the Sun (at least 3x it), so the eye
        // never nears its edge: the parallax fades smoothly on long trips instead of snapping.
        const float skyRadius = std::max(settings.skyRadiusPc, 3.0f * float(length(view.eye)));
        k.eye = {float(view.eye.x), float(view.eye.y), float(view.eye.z), skyRadius};
        // With the tree, everything in this pass takes the auto-gain (one exposure for the stars).
        // The dome's starlight fades out as the tree's glow fades in.
        k.scale = surfaceScale * settings.skyStrength * (treeOn ? autoFactor : 1.0f);
        // The nebula exposure brightens the hydrogen glow with the cards, not the stars.
        k.emission = {skyEmission_[0], skyEmission_[1], skyEmission_[2], settings.emissionStrength * settings.exposureBoost};
        k.saturation = settings.skySaturation;
        k.gain = photoGain;
        k.contrast = settings.skyPhoto ? settings.skyPhotoContrast : 1.0f;
        k.contrastRef = settings.skyPhotoRef;
        k.starlight = 1.0f - treeGlowWeight;
        // The glow holds light per pixel with both gains in; in dome texel units it is divided out.
        k.glowToTexel = treeGlow ? treeGlowWeight / (surfaceScale * settings.skyStrength * autoFactor * photoGain) : 0.0f;
        k.viewportWidth = float(output->width());
        k.viewportHeight = float(output->height());
        cmd.setPipeline(skyPipeline_.get());
        k.glowLevel = kPointLevel;
        cmd.setBytes(rhi::ShaderStage::Fragment, 0, &k, sizeof k);
        cmd.setTexture(rhi::ShaderStage::Fragment, 0, skyTex_ ? skyTex_.get() : blackTex_.get());
        cmd.setTexture(rhi::ShaderStage::Fragment, 1, treeGlow ? glow_.get() : blackTex_.get());
        cmd.setTexture(rhi::ShaderStage::Fragment, 2, treeGlow ? glowPoints_.get() : blackTex_.get());
        cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    }
    if (treeOn) tree_->drawStars(cmd);
    if (settings.nebulae && !cards_.empty()) {
        cmd.setPipeline(nebulaPipeline_.get());
        for (const Card& card : cards_) {
            const data::Nebula& n = *card.nebula;
            const float fade = nebulaFade(n, view.eye);
            const float scale = surfaceScale * n.peak * settings.nebulaStrength * settings.exposureBoost;
            if (fade <= 0.0f) continue;
            NebulaUniforms nu{};
            std::memcpy(nu.viewProj.m, view.viewProj.m, sizeof nu.viewProj.m);
            const DVec3 c = n.center - view.eye;  // in double: full precision near the card
            nu.center = {float(c.x), float(c.y), float(c.z), 0.0f};
            nu.halfRight = {float(n.halfRight.x), float(n.halfRight.y), float(n.halfRight.z), 0.0f};
            nu.halfUp = {float(n.halfUp.x), float(n.halfUp.y), float(n.halfUp.z), 0.0f};
            nu.scale = scale * fade;
            nu.occlusion = n.galaxy ? 0.0f : settings.nebulaOcclusion * fade;
            cmd.setBytes(rhi::ShaderStage::Vertex, 0, &nu, sizeof nu);
            cmd.setBytes(rhi::ShaderStage::Fragment, 0, &nu, sizeof nu);
            cmd.setTexture(rhi::ShaderStage::Fragment, 0, card.texture.get());
            cmd.draw(rhi::PrimitiveTopology::Triangle, 6);
        }
    }
    if (stars_) {
        cmd.setPipeline(starPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, stars_.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &u, sizeof u);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufSuppress, &sup, sizeof sup);
        cmd.draw(rhi::PrimitiveTopology::Point, fixedCount_);
    }
    if (field_ && settings.fieldStars) {
        StarUniforms f = u;
        f.recordBase = kFieldBase;
        f.tint = settings.fieldTint ? 1.0f : 0.0f;
        // The auto-gain lifts only the sparse catalogue stars, not Gaia's millions, which at the
        // zoomed-out views would wash the sky out to white in the bloom.
        f.magReference -= magReferenceOffset;
        if (treeGlow && !settings.fieldTint) {  // its faint stars are partly in the glow (above)
            f.faintFlux = settings.treeStarFlux;
            f.faintKeep = 1.0f - treeGlowWeight;
        }
        cmd.setPipeline(starPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, field_.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &f, sizeof f);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufSuppress, &sup, sizeof sup);
        cmd.draw(rhi::PrimitiveTopology::Point, fieldCount_, kFieldBase);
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

    // A black hole near enough to bend the view: the scene, lensed (with its disc), replaces it.
    rhi::Texture* scene = hdr_.get();
    if (lensTarget_ && BlackHoleLens::visible(*lensTarget_, view, lens_->settings.minPixels))
        scene = lens_->apply(cmd, hdr_.get(), view, *lensTarget_, k, settings.skyDome ? skyTex_.get() : nullptr);

    bloom_.falloff = settings.bloomFalloff;
    bloom_.threshold = settings.bloomThreshold;
    bloom_.pixelScale = view.pixelScale;
    if (settings.bloom) bloom_.apply(cmd, scene, resolved ? &resolved->bloomDisks() : nullptr);

    rhi::Texture* bloomTex = bloom_.result() ? bloom_.result() : scene;
    TonemapUniforms t{settings.displayExposure, settings.bloom && bloom_.result() ? settings.bloomStrength : 0.0f,
                      float(output->width()), float(output->height())};
    cmd.beginRenderPass({.colorTarget = output, .load = rhi::LoadOp::DontCare, .label = "tonemap"});
    cmd.setPipeline(tonemapPipeline_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 0, scene);
    cmd.setTexture(rhi::ShaderStage::Fragment, 1, bloomTex);
    cmd.setBytes(rhi::ShaderStage::Fragment, 0, &t, sizeof t);
    cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    cmd.endRenderPass();
}

}  // namespace sc
