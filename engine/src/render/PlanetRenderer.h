#pragma once

// Draws Solar System bodies as lit spheres once they are more than a pixel or two across
// (shaders/metal/Planet.metal), cross-fading from their catalogue points. Image maps load in the
// background the first time a body is close enough to show one, and so do shape models: a body
// with one is drawn as its mesh once loaded (its ellipsoid of half-extents until then). Meshes
// need a depth target: see needsDepth().

#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ShaderShared.h"
#include "app/SolarBodies.h"
#include "data/StarCatalog.h"
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

class PlanetRenderer {
public:
    struct Entry {
        uint32_t record;     // catalogue index
        double radiusPc;
        double distancePc;
        float diskPixels;    // angular radius in pixels
        DVec3 rel;           // centre relative to the eye, parsecs
    };

    PlanetRenderer(rhi::Device& device, rhi::PixelFormat hdrFormat);

    // Picks the bodies to draw this frame and builds their instances. Fades each body's
    // catalogue point as its disk comes in, and hides points behind a drawn disk (edits the
    // records' absMag: call after SolarBodies::update and before uploading the records).
    void prepare(const View& view, const SolarBodies& bodies, data::StarCatalog& catalog);
    // Draws into the current render pass (the HDR target), over the stars. If needsDepth(), the
    // pass must have a Depth32Float target (cleared to 1).
    void draw(rhi::CommandList& cmd, const View& view) const;
    bool needsDepth() const { return meshDraws_ > 0; }

    const std::vector<Entry>& entries() const { return entries_; }  // near to far
    float diskPixels(uint32_t record) const;
    // True if a point at rel (eye-relative, pc) is behind a drawn disk other than `except`'s.
    bool occludes(const DVec3& rel, uint32_t except) const;

    // Display radiance of full sunlight on a white surface at 1 AU, and how it falls with
    // distance (exponent of 1 AU / r): eased from the physical 2, so the outer planets are
    // dimmer without vanishing. Kept below the bloom threshold: bodies do not glow.
    float sunlitRadiance = 1.4f;
    float distanceExponent = 0.35f;
    float nightLights = 0.5f;

private:
    struct Image {
        uint32_t width = 0, height = 0;
        std::vector<uint8_t> bgra;
    };
    struct Tex {
        std::future<Image> pending;
        std::unique_ptr<rhi::Texture> texture;
        bool failed = false;
    };
    rhi::Texture* texture(const std::string& file);  // null until loaded; starts the load

    struct MeshData {
        std::vector<BodyMeshVertex> vertices;  // in mean radii
        std::vector<uint32_t> indices;
        float reach = 0;                        // farthest vertex from the centre (radii)
    };
    struct Mesh {
        std::future<MeshData> pending;
        std::unique_ptr<rhi::Buffer> vertices, indices;
        uint32_t indexCount = 0;
        float reach = 0;
        bool failed = false;
    };
    const Mesh* mesh(const std::string& file, double radiusKm);  // null until loaded; starts the load

    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> pipeline_;       // no depth target
    std::unique_ptr<rhi::RenderPipeline> pipelineDepth_;  // the same, in a pass with a depth target
    std::unique_ptr<rhi::RenderPipeline> meshPipeline_;
    std::unique_ptr<rhi::Texture> white_;
    std::unordered_map<std::string, Tex> textures_;
    std::unordered_map<std::string, Mesh> meshes_;
    const SolarBodies* bodies_ = nullptr;

    struct Draw {
        PlanetInstance inst;
        rhi::Texture* tex[4];
        const Mesh* mesh;  // drawn as this mesh, or null
    };
    int meshDraws_ = 0;
    std::vector<Entry> entries_;
    std::vector<Draw> draws_;  // far to near
};

}  // namespace sc
