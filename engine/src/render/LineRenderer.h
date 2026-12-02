#pragma once

#include <array>
#include <memory>
#include <vector>

#include "render/TextRenderer.h"  // Rgba8
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

// World-space line segments drawn as screen-aligned, anti-aliased strips of a given pixel width.
// Queue segments for a frame, then draw them in one instanced pass over the output.
class LineRenderer {
public:
    LineRenderer(rhi::Device& device, rhi::PixelFormat outputFormat);

    void begin(const View& view);
    void addLine(const DVec3& a, const DVec3& b, Rgba8 color, float widthPx);
    // Circle in the plane spanned by unit vectors u and v.
    void addCircle(const DVec3& centre, double radius, const DVec3& u, const DVec3& v, Rgba8 color, float widthPx,
                   int segments = 128);
    void flush(rhi::CommandList& cmd, rhi::Texture* target);

private:
    struct Segment {
        float ax, ay, az, bx, by, bz;
        Rgba8 color;
        float width;
    };
    static_assert(sizeof(Segment) == 32, "must match Lines.metal");

    static constexpr size_t kRingSize = 3;
    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> pipeline_;
    std::array<std::unique_ptr<rhi::Buffer>, kRingSize> ring_;
    size_t ringIndex_ = 0;
    std::vector<Segment> segments_;
    View view_;
};

}  // namespace sc
