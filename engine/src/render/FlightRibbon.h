#pragma once

#include <array>
#include <memory>
#include <vector>

#include "render/Camera.h"
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

// Draws a fly-to route as a flat ribbon lying level (facing Galactic north, like a road), a little
// below the camera's path, with chevrons toward the destination. The road's width and drop are set
// by the route's local scale where the camera is now (smaller where the route's own scale is, near
// the star), so near the camera it is a road you ride above, and further out it narrows in
// perspective to a thin plotted line (never thinner than minPixels) running straight into the star.
class FlightRibbon {
public:
    FlightRibbon(rhi::Device& device, rhi::PixelFormat outputFormat);

    void draw(rhi::CommandList& cmd, rhi::Texture* target, const View& view, const OrbitCamera::RouteDisplay& route,
              float timeSeconds);

    float halfWidth = 0.025f;  // of the route's local scale at the camera (FlightPath::Sample::sigma)
    float drop = 0.08f;        // below the camera's path, same units
    float minPixels = 2.5f;    // narrowest drawn width, in points
    float red = 1.0f, green = 0.73f, blue = 0.43f;  // amber, as the HUD accent (sRGB)

private:
    struct Vertex {
        float x, y, z;   // camera-relative
        float u;         // along the ribbon, in ribbon widths
        float v;         // across, -1..1
        float intensity; // opacity and brightness multiplier
    };
    static_assert(sizeof(Vertex) == 24, "must match Ribbon.metal");

    static constexpr size_t kRingSize = 3;
    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> pipeline_;
    std::array<std::unique_ptr<rhi::Buffer>, kRingSize> ring_;
    size_t ringIndex_ = 0;
    std::vector<Vertex> vertices_;
    // Chevron phase: advanced by the camera's travel so the chevrons stay put on the road.
    const FlightPath* lastPath_ = nullptr;
    double lastS_ = 0, uOffset_ = 0;
};

}  // namespace sc
