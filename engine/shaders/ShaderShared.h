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

// Stars drawn as resolved disks: their point sprites are faded out by 'keep'.
#define SC_MAX_RESOLVED 16
// Peak HDR intensity of a star sprite. ResolvedStars matches a young disk's radiance to it.
#define SC_STAR_PEAK 40.0f
// Sprite size: sizeMin * flux^0.25 up to sizeMax; past that it keeps growing slowly, as
// flux^SC_STAR_SIZE_GROWTH, up to SC_STAR_SIZE_CEIL x sizeMax. Without the slow growth a very
// bright star (the Sun from ~1 AU out to ~17,000 AU) would look identical over a huge zoom range.
#define SC_STAR_SIZE_GROWTH 0.04f
#define SC_STAR_SIZE_CEIL 2.5f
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
    float _pad0, _pad1;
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
    float _pad0, _pad1;
};

enum SurfaceBufferIndex { kSurfBufInstances = 0, kSurfBufUniforms = 1 };

// A star close enough to be drawn as a resolved sphere.
struct SurfaceInstance {
    float centerX, centerY, centerZ;  // camera-relative, parsecs (computed in double on the CPU)
    float radius;                     // parsecs
    float colorR, colorG, colorB;     // linear, brightest channel = 1
    float fade;                       // 0..1 disk opacity while it becomes resolved
    float surfaceRadiance;            // HDR radiance at disk centre
    float coronaStrength;             // relative to surface radiance
    float seed;                       // per-star variation for surface detail
    float _pad0;
};

struct SurfaceUniforms {
    sc_float4x4 viewProj;
    float pixelAngle;  // radians per pixel (vertical)
    float time;        // seconds
    float _pad0, _pad1;
};
