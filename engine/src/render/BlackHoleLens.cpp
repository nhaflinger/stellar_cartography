#include "render/BlackHoleLens.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace sc {

namespace {

// A blackbody's colour (linear sRGB, brightest channel 1): Planck's law through the CIE 1931
// colour-matching functions (the multi-lobe Gaussian fit of Wyman, Sloan & Shirley 2013), as the
// pipeline colours the stars (sc_pipeline/color.py).
double lobe(double lam, double mu, double s1, double s2) {
    const double s = lam < mu ? s1 : s2;
    return std::exp(-0.5 * (lam - mu) / s * (lam - mu) / s);
}

void blackbodyRgb(double t, float rgb[3]) {
    double X = 0, Y = 0, Z = 0;
    for (double lam = 380.0; lam <= 780.0; lam += 5.0) {
        const double planck = std::pow(lam, -5.0) / std::expm1(1.438776877e7 / (lam * t));
        X += planck * (1.056 * lobe(lam, 599.8, 37.9, 31.0) + 0.362 * lobe(lam, 442.0, 16.0, 26.7) -
                       0.065 * lobe(lam, 501.1, 20.4, 26.2));
        Y += planck * (0.821 * lobe(lam, 568.8, 46.9, 40.5) + 0.286 * lobe(lam, 530.9, 16.3, 31.1));
        Z += planck * (1.217 * lobe(lam, 437.0, 11.8, 36.0) + 0.681 * lobe(lam, 459.0, 26.0, 13.8));
    }
    double r = 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
    double g = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z;
    double b = 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;
    r = std::max(r, 0.0), g = std::max(g, 0.0), b = std::max(b, 0.0);
    const double m = std::max({r, g, b, 1e-300});
    rgb[0] = float(r / m), rgb[1] = float(g / m), rgb[2] = float(b / m);
}

}  // namespace

BlackHoleLens::BlackHoleLens(rhi::Device& device) : device_(device) {
    pipeline_ = device_.createRenderPipeline({
        .vertexEntry = "fullscreenVertex",
        .fragmentEntry = "lensFragment",
        .colorFormat = rhi::PixelFormat::RGBA16Float,
        .blend = rhi::BlendMode::Opaque,
        .topology = rhi::PrimitiveTopology::Triangle,
        .debugName = "black hole lens",
    });
    constexpr int kLut = 256;
    std::vector<uint8_t> bgra(kLut * 4);
    for (int i = 0; i < kLut; ++i) {
        const double t = std::pow(10.0, kLutMinLog + (kLutMaxLog - kLutMinLog) * i / (kLut - 1));
        float rgb[3];
        blackbodyRgb(t, rgb);
        for (int c = 0; c < 3; ++c) bgra[size_t(i) * 4 + size_t(2 - c)] = uint8_t(std::lround(rgb[c] * 255.0f));
        bgra[size_t(i) * 4 + 3] = 255;
    }
    lut_ = device_.createTexture({.width = kLut, .height = 1, .format = rhi::PixelFormat::BGRA8Unorm, .debugName = "blackbody colours"});
    device_.uploadTexture(lut_.get(), bgra.data(), bgra.size());
    const uint16_t zero[4] = {};
    black_ = device_.createTexture({.width = 1, .height = 1, .format = rhi::PixelFormat::RGBA16Float, .debugName = "black"});
    device_.uploadTexture(black_.get(), zero, sizeof zero);
}

bool BlackHoleLens::visible(const LensTarget& t, const View& view, float minPixels) {
    if (!(t.rsPc > 0) || view.height == 0) return false;
    const DVec3 rel = t.position - view.eye;
    const double d = length(rel);
    const double pixelsPerRadian = double(view.height) / double(view.fovY);
    // The largest bend on screen is at the Einstein ring, sqrt(2 Rs / D): there the deflection is
    // about the ring's own angle. A disc counts while it is a pixel across.
    const double ring = std::sqrt(2.0 * t.rsPc / d);
    const double disc = t.discKind != SC_LENS_DISC_NONE ? t.discOuterRs * t.rsPc / d : 0.0;
    if (std::max(ring, disc) * pixelsPerRadian < minPixels) return false;
    // In front of the eye, or near enough that its bending reaches the view anyway.
    const double ahead = dot(rel / d, view.forward);
    const double half = 0.5 * double(view.fovY) * std::max(1.0, double(view.width) / double(view.height));
    return ahead > std::cos(std::min(half + 3.0 * std::max(ring, disc), kPi));
}

rhi::Texture* BlackHoleLens::apply(rhi::CommandList& cmd, rhi::Texture* scene, const View& view, const LensTarget& t,
                                   const SkyUniforms& sky, rhi::Texture* dome) {
    if (!out_ || out_->width() != scene->width() || out_->height() != scene->height())
        out_ = device_.createTexture({.width = scene->width(),
                                      .height = scene->height(),
                                      .format = rhi::PixelFormat::RGBA16Float,
                                      .usage = rhi::TextureUsage::ShaderRead | rhi::TextureUsage::RenderTarget,
                                      .debugName = "lensed scene"});
    LensUniforms u{};
    std::memcpy(u.viewProj.m, view.viewProj.m, sizeof u.viewProj.m);
    const double th = std::tan(0.5 * double(view.fovY)), ta = th * double(view.width) / double(view.height);
    const double cx[4] = {-1, 1, -1, 1}, cy[4] = {-1, -1, 1, 1};
    for (int i = 0; i < 4; ++i) {
        const DVec3 r = view.forward + view.right * (cx[i] * ta) + view.up * (cy[i] * th);
        u.rayCorner[i] = {float(r.x), float(r.y), float(r.z), 0.0f};
    }
    const DVec3 eye = (view.eye - t.position) / t.rsPc;  // in double: the eye may be 10^12 Rs out
    u.eye = {float(eye.x), float(eye.y), float(eye.z), float(double(view.height) / double(view.fovY))};
    u.discNormal = {float(t.discNormal.x), float(t.discNormal.y), float(t.discNormal.z), t.discKind};
    u.discInner = t.discInnerRs;
    u.discOuter = t.discOuterRs;
    u.discTemp = t.discTemp;
    u.discRadiance = t.discRadiance;
    u.viewportWidth = float(scene->width());
    u.viewportHeight = float(scene->height());
    u.marchImpact = settings.marchImpact;
    u.stepAngle = settings.stepAngle;
    u.maxSteps = settings.maxSteps;
    u.lutMinLog = kLutMinLog;
    u.lutMaxLog = kLutMaxLog;
    cmd.beginRenderPass({.colorTarget = out_.get(), .load = rhi::LoadOp::DontCare, .label = "black hole lens"});
    cmd.setPipeline(pipeline_.get());
    cmd.setBytes(rhi::ShaderStage::Fragment, 0, &u, sizeof u);
    cmd.setBytes(rhi::ShaderStage::Fragment, 1, &sky, sizeof sky);
    cmd.setTexture(rhi::ShaderStage::Fragment, 0, scene);
    cmd.setTexture(rhi::ShaderStage::Fragment, 1, dome ? dome : black_.get());
    cmd.setTexture(rhi::ShaderStage::Fragment, 2, lut_.get());
    cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
    cmd.endRenderPass();
    return out_.get();
}

}  // namespace sc
