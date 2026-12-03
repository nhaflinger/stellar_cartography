#include "render/StarRenderer.h"

#include <cstring>

#include "ShaderShared.h"

namespace sc {

static_assert(sizeof(StarUniforms) == 128, "StarUniforms layout must match the shader");
static_assert(sizeof(TonemapUniforms) == 16, "TonemapUniforms layout must match the shader");

StarRenderer::StarRenderer(rhi::Device& device, rhi::PixelFormat outputFormat) : device_(device), bloom_(device) {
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
    tonemapPipeline_ = device_.createRenderPipeline({
        .vertexEntry = "fullscreenVertex",
        .fragmentEntry = "tonemapFragment",
        .colorFormat = outputFormat,
        .blend = rhi::BlendMode::Opaque,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "tonemap",
    });
}

void StarRenderer::setCatalog(const data::StarCatalog& catalog) {
    starCount_ = static_cast<uint32_t>(catalog.stars.size());
    stars_.reset();
    if (starCount_ == 0) return;
    stars_ = device_.createBuffer({
        .size = catalog.stars.size() * sizeof(data::StarRecord),
        .memory = rhi::MemoryUsage::GpuOnly,
        .initialData = catalog.stars.data(),
        .debugName = "star records",
    });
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

    cmd.beginRenderPass({.colorTarget = hdr_.get(), .load = rhi::LoadOp::Clear, .clear = {0, 0, 0, 0}});
    if (stars_) {
        cmd.setPipeline(starPipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kStarBufRecords, stars_.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufUniforms, &u, sizeof u);
        cmd.setBytes(rhi::ShaderStage::Vertex, kStarBufSuppress, &sup, sizeof sup);
        cmd.draw(rhi::PrimitiveTopology::Point, starCount_);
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
        cmd.setPipeline(surfacePipeline_.get());
        cmd.setBuffer(rhi::ShaderStage::Vertex, kSurfBufInstances, buf.get());
        cmd.setBytes(rhi::ShaderStage::Vertex, kSurfBufUniforms, &su, sizeof su);
        cmd.setBytes(rhi::ShaderStage::Fragment, kSurfBufUniforms, &su, sizeof su);
        cmd.draw(rhi::PrimitiveTopology::Triangle, 6, 0, uint32_t(inst.size()));
    }
    cmd.endRenderPass();

    bloom_.falloff = settings.bloomFalloff;
    bloom_.threshold = settings.bloomThreshold;
    if (settings.bloom) bloom_.apply(cmd, hdr_.get());

    rhi::Texture* bloomTex = bloom_.result() ? bloom_.result() : hdr_.get();
    TonemapUniforms t{settings.displayExposure, settings.bloom && bloom_.result() ? settings.bloomStrength : 0.0f,
                      float(output->width()), float(output->height())};
    cmd.beginRenderPass({.colorTarget = output, .load = rhi::LoadOp::DontCare});
    cmd.setPipeline(tonemapPipeline_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 0, hdr_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 1, bloomTex);
    cmd.setBytes(rhi::ShaderStage::Fragment, 0, &t, sizeof t);
    cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    cmd.endRenderPass();
}

}  // namespace sc
