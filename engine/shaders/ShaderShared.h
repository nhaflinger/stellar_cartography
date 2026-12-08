// Structures shared between C++ and Metal Shading Language. Layouts must match exactly.
#pragma once

#ifdef __METAL_VERSION__
#include <metal_stdlib>
typedef metal::float4x4 sc_float4x4;
typedef metal::float4 sc_float4;
#else
struct alignas(16) sc_float4x4 { float m[16]; };
struct alignas(16) sc_float4 { float x, y, z, w; };
#endif

enum StarBufferIndex { kStarBufRecords = 0, kStarBufUniforms = 1, kStarBufSuppress = 2 };

// Stars drawn as resolved disks: their points are faded out by 'keep'.
#define SC_MAX_RESOLVED 16
// Star light is linear in flux up to SC_STAR_KNEE, then logarithmic (see starLight in
// Photometry.h, mirrored in Stars.metal): keeps the Sun seen from a few AU (~1e12 x a naked-eye
// star) within half-float range and the glow on screen, while staying monotonic in flux.
#define SC_STAR_KNEE 1000.0f
#define SC_FLAG_BODY 64u           // data::StarFlag::Body
#define SC_BODY_POINT_MAX 1.8f     // brightest a body's point is drawn (below the bloom threshold)
struct StarSuppressList {
    unsigned int count;
    unsigned int _pad0, _pad1, _pad2;
    unsigned int index[SC_MAX_RESOLVED];
    float keep[SC_MAX_RESOLVED];  // 1 = draw sprite normally, 0 = hide it
};

struct StarUniforms {
    sc_float4x4 viewProj;   // camera-relative: positions are (star - camera) before transform
    sc_float4 cameraPos;    // xyz = camera position, parsecs (high part)
    sc_float4 cameraPosLow; // xyz = remainder (eye - high): two-float precision near stars
    float magReference;     // apparent magnitude rendered at flux 1.0
    float exposure;         // linear flux multiplier
    float pointSizeMin;     // pixels
    float pointSizeMax;     // pixels
    float fluxCutoff;       // stars fainter than this (after exposure) are culled
    float saturation;       // 1 = physical blackbody hue
    unsigned int recordBase;  // index of the bound buffer's first record (vertex_id is the catalogue index)
    float tint;               // 1: every star in a flat marker colour (shows which layer it is in)
    // With the star tree's glow: stars fainter than faintFlux fade out of the points by faintKeep
    // (and into the glow, fieldGlowVertex). faintFlux 0: no fading.
    float faintFlux;
    float faintKeep;
    float glowEnergy;         // fieldGlowVertex: a glow pixel's light per unit flux
    float glowSaturation;     // fieldGlowVertex: the glow's colour saturation
    unsigned int glowStride;  // fieldGlowVertex: every glowStride-th star, with glowStride times its light
    float _pad0, _pad1, _pad2;
};

// The star tree (Stars.metal, render/StarTreeStream). Opened nodes' points are drawn twice over,
// each point once: the stars bright enough to see as points into the HDR target (treeStarVertex),
// the rest as single pixels into a half-size glow target (treeGlowVertex), with the unopened
// subtrees as soft blobs of their summed light (treeSplatVertex). The sky shader adds the glow to
// the hydrogen glow and gives it the photographic look, as it did the dome's starlight.
enum TreeBufferIndex { kTreeBufPoints = 0, kTreeBufDraw = 1, kTreeBufUniforms = 2, kTreeBufTable = 3 };

// One node's points (per draw call: vertex_id runs over the range of its points drawn).
struct TreeDraw {
    float originX, originY, originZ;  // the node cube's low corner, eye-relative (parsecs)
    float step;                       // parsecs per position unit (2 half / 65536)
    unsigned int base;                // its slot's first point in the pool
    unsigned int first, stride;       // the glow pass: points first, first + stride, ... (each counts stride times)
    unsigned int _pad0;
};

struct TreeSplat {
    float cx, cy, cz;   // light-weighted centroid, eye-relative (parsecs)
    float sigma;        // spread along each axis (parsecs)
    float r, g, b;      // colour (linear, saturated as the glow)
    float flux;         // its flux at 1 parsec (as a point's, so flux at d is flux / d^2)
};

// An unopened node drawn as its light grid (light.bin): one instance per non-empty cell.
struct TreeGridDraw {
    float originX, originY, originZ;  // the node cube's low corner, eye-relative (parsecs)
    float edge;                       // a cell's edge (parsecs)
    float flux;                       // the subtree's flux at 1 parsec (a cell holds its fraction)
    float sigma;                      // a cell's blob spread (parsecs)
    unsigned int first;               // its first cell in the cell buffer
    unsigned int count;               // its cells
};

// The table (256 float4, per draw pass): rgb = colour per colour code (saturated for the pass),
// w = flux at 1 parsec per magnitude code (10^(-0.4 (M - 5 - magReference)) x exposure).
struct TreeUniforms {
    sc_float4x4 viewProj;     // camera-relative
    float fluxCutoff;         // a point is a star if its flux reaches this, else glow
    float pointSize;          // pixels: a star's point
    float glowEnergy;         // a glow pixel's light per unit flux (pi pointSize^2 / 24, per HDR pixel)
    float pixelAngle;         // radians per pixel of the target
    float viewportWidth, viewportHeight;  // of the target
    float _pad0;
    unsigned int gridSize;    // cells per axis of a light grid
};

enum TextBufferIndex { kTextBufVertices = 0, kTextBufUniforms = 1 };

struct TextUniforms {
    float viewportWidth, viewportHeight;  // pixels
    float atlasWidth, atlasHeight;        // pixels
};

enum LineBufferIndex { kLineBufSegments = 0, kLineBufUniforms = 1 };

struct LineUniforms {
    sc_float4x4 viewProj;                 // camera-relative (segments are already relative to the eye)
    float viewportWidth, viewportHeight;  // pixels
    float _pad0, _pad1;
};

enum RibbonBufferIndex { kRibbonBufVertices = 0, kRibbonBufUniforms = 1 };

struct RibbonUniforms {
    sc_float4x4 viewProj;   // camera-relative
    float colorR, colorG, colorB;  // sRGB
    float time;             // seconds, animates the chevrons
};

// A black hole's lensing and its accretion flow (Lens.metal, render/BlackHoleLens): a full-screen
// pass from the scene's HDR target to another. Lengths in Schwarzschild radii, the hole at the origin.
#define SC_LENS_DISC_NONE 0.0f
#define SC_LENS_DISC_THIN 1.0f   // a thin disc in the orbital plane: opaque, thinning at its edge
#define SC_LENS_DISC_GLOW 2.0f   // an optically thin glow round the hole (Sgr A*)
struct LensUniforms {
    sc_float4x4 viewProj;      // camera-relative, as the scene's (directions are projected as points 1 pc out)
    sc_float4 rayCorner[4];    // world directions through the screen corners: BL, BR, TL, TR
    sc_float4 eye;             // xyz: the eye relative to the hole (Schwarzschild radii); w: pixels per radian
    sc_float4 discNormal;      // xyz: the disc's (orbit's) unit normal, along its angular momentum; w: SC_LENS_DISC_*
    float discInner, discOuter;  // its edges (Schwarzschild radii); the glow's radius in discOuter
    float discTemp;              // its hottest temperature (K), before Doppler and gravitational shifts
    float discRadiance;          // HDR radiance of its hottest part, seen at rest
    float viewportWidth, viewportHeight;  // pixels
    float marchImpact;           // rays passing closer than this are traced through the hole's field
    float stepAngle;             // radians per step of the trace
    float maxSteps;
    float lutMinLog, lutMaxLog;  // the blackbody colour table: log10 temperature at its ends
    float _pad0;
};

struct TonemapUniforms {
    float exposure;
    float bloomStrength;   // 0 = no bloom
    float outputWidth, outputHeight;
};

struct BloomUniforms {
    float srcTexelWidth, srcTexelHeight;  // 1 / source size
    float dstWidth, dstHeight;            // pixels
    float radius;                         // upsample filter radius, in source texels
    float maxLuminance;                   // >0: clamp each input tap (first downsample) so nothing runs away
    float weight;                         // upsample: scale of the coarser level added in
    float threshold;                      // first downsample: only light above this luminance glows
};

// Close-up stars are drawn stopped down to display brightness, far below their real surface
// brightness, so on their own they barely bloom. The first bloom downsample multiplies the light
// inside these disks by `boost` before thresholding, so a resolved star glares like the bright
// thing it is without making the starfield's glow any stronger.
struct BloomDisks {
    float count;
    float _pad[3];
    float disk[SC_MAX_RESOLVED][4];  // centre x, y (uv), radius (fraction of the image height), boost; the shape comes from the HDR alpha
};

// The sky dome (Sky.metal): the faint stars' glow, a Galactic longitude-latitude map.
struct SkyUniforms {
    sc_float4 rayCorner[4];  // world directions through the screen corners: BL, BR, TL, TR
    sc_float4 eye;           // xyz: the eye (parsecs, from the Sun); w: the dome's radius (parsecs)
    sc_float4 emission;      // rgb: the hydrogen glow's colour (the map's alpha); w: its strength
    float scale;             // texel value -> HDR light per pixel (photometry matched to the star points)
    float saturation;        // 1 = its real colour
    float viewportWidth, viewportHeight;  // pixels
    // The photographic look (1, 1 for the eye's): brightness times gain, and contrast as a power
    // of brightness about contrastRef (texel units), so dark lanes deepen and star clouds stand out.
    float gain, contrast, contrastRef;
    float starlight;         // 1: the faint stars' light; 0: hydrogen only (the star tree draws the stars)
    float glowToTexel;       // the star tree's glow (textures 1, 2) -> dome texel units; 0: none
    float glowLevel;         // the mip level its faint points' glow (texture 2) is read at: their smoothing
    float _pad2, _pad3;
};

// A nebula's image card (Nebula.metal).
struct NebulaUniforms {
    sc_float4x4 viewProj;    // camera-relative
    sc_float4 center;        // xyz: the card's centre, eye-relative (parsecs)
    sc_float4 halfRight;     // xyz: half its width along the image's right (parsecs)
    sc_float4 halfUp;        // xyz: half its height along the image's up (parsecs)
    float scale;             // texel (linear) -> HDR light per pixel, with the fade
    float occlusion;         // how much of the light behind its brightest parts it hides (0..1), with the fade
    float _pad1, _pad2;
};


enum SurfaceBufferIndex { kSurfBufInstances = 0, kSurfBufUniforms = 1 };

#define SC_MAX_SPOTS 24
#define SC_MAX_PROMS 6

// A star close enough to be drawn as a resolved sphere. Its spots and prominences are worked out
// on the CPU each frame (from the star and the date) and listed here, already rotated and with
// those on the far side culled, so the shader only measures distances to them.
struct SurfaceInstance {
    float centerX, centerY, centerZ;  // camera-relative, parsecs (computed in double on the CPU)
    float radius;                     // parsecs
    float colorR, colorG, colorB;     // linear, brightest channel = 1
    float fade;                       // 0..1 disk opacity while it becomes resolved
    float surfaceRadiance;            // HDR radiance at disk centre
    float coronaStrength;             // relative to surface radiance
    float seed;                       // per-star variation for surface detail
    float granScale;                  // granulation texture tiles per unit of surface normal
    float limbR, limbG, limbB;        // limb-darkening coefficient per channel (I = 1 - u(...))
    float granContrast;               // rms intensity contrast of granulation (0 = none)
    float axisX, axisY, axisZ;        // rotation axis (unit)
    float spin;                       // rotation angle now, radians
    float activity;                   // 0..1: sunspot coverage now (includes the activity cycle)
    float granPhase;                  // granulation turnover phase (cycles, from the date)
    float granBlur;                   // mip bias: softens cell edges (giants' cells are diffuse)
    float beltLat;                    // spot belt latitude now, radians; < 0: spots at any latitude
    float spotLifeDays;               // typical spot lifetime, days
    float spotCount;                  // spots listed below
    float promCount;                  // prominences listed below
    float promTop;                    // highest any prominence (or its wisps) reaches, radii above the limb
    float spots[SC_MAX_SPOTS][4];     // centre direction (camera-relative axes, unit), radius (radians)
    float proms[SC_MAX_PROMS][8];     // loop centre position angle (rad, in the shader's e1/e2 frame), -, -, half-span (rad); height (radii), strength, noise seed, strands
};

struct SurfaceUniforms {
    sc_float4x4 viewProj;
    float pixelAngle;  // radians per pixel (vertical)
    float time;        // seconds of viewing (unused by the surface; rotation is precomputed)
    float days;        // the date: days since J2000.0 (spots and prominences are listed per star by the CPU)
    float _pad0;
};

// ---- Solar System bodies (Planet.metal, render/PlanetRenderer) --------------------------------
// One draw per body, far to near, premultiplied-alpha over the stars. Lengths are in the body's
// radii, relative to the eye: full precision whatever the body's size or distance. A body with a
// shape model is drawn as its mesh (bodyMeshVertex / bodyMeshFragment) once it has loaded; the
// meshes are depth-tested, each in its own slice of the depth range (nearer bodies nearer slices),
// so they hide their own far side while the far-to-near order still decides between bodies.
#define SC_MAX_PLANETS 24
enum PlanetFlags { kPlanetTexture = 1, kPlanetNight = 2, kPlanetClouds = 4, kPlanetRings = 8, kPlanetFullscreen = 16, kPlanetEllipsoid = 32,
                   kPlanetTint = 64,   // the day map times color.rgb (an exoplanet's style map, shaded)
                   kPlanetGlow = 128 }; // the night texture glows everywhere, times ring.w (lava, hot giants)
enum PlanetBufferIndex { kPlanetBufInstance = 0, kPlanetBufUniforms = 1, kPlanetBufMesh = 2 };
enum PlanetTextureIndex { kPlanetTexDay = 0, kPlanetTexNight = 1, kPlanetTexClouds = 2, kPlanetTexRing = 3 };

struct PlanetInstance {
    sc_float4 center;   // xyz: centre (radii, eye-relative); w: radius (parsecs), scales to clip space
    sc_float4 sunDir;   // xyz: unit vector from the body to the Sun; w: display radiance of full sunlight
    sc_float4 axisX;    // body-fixed axes in world (Galactic) coordinates: x (prime meridian)...
    sc_float4 axisY;    // ...y (90 deg east)
    sc_float4 axisZ;    // ...z (north pole); axisX.w: quad radius (radii); axisY.w: opacity; axisZ.w: flags
    sc_float4 color;    // rgb: mean colour (linear) where there is no map; w: atmosphere strength
    sc_float4 atmo;     // rgb: atmosphere rim colour (linear); w: halo thickness (radii)
    sc_float4 ring;     // x, y: ring inner and outer radius (radii); z: night-lights strength
    sc_float4 occluder; // xyz: the Sun's centre (radii, eye-relative); w: its radius (radii), 0 = none
    sc_float4 shape;    // xyz: semi-axes along axisX, axisY, axisZ (radii) when kPlanetEllipsoid
    sc_float4 depth;    // meshes: x: the slice's near depth, y: its size, z: nearest distance (radii), w: 1 / depth span
};

// A shape-model vertex: position and normal in body-fixed axes, position in the body's radii.
struct BodyMeshVertex {
    float px, py, pz;
    float nx, ny, nz;
};

struct PlanetUniforms {
    sc_float4x4 viewProj;
    sc_float4 rayCorner[4];  // world directions through the screen corners (full-screen draws): BL, BR, TL, TR
    float pixelAngle;        // radians per pixel
    float _pad0, _pad1, _pad2;
};
