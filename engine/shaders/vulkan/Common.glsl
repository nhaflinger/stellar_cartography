// Shared by every Vulkan shader: the binding scheme, the samplers and Metal's helpers.
//
// The GLSL shaders are hand ports of the Metal ones (../*.metal), one file per entry point, named
// after it. Keep the two in step: a change to a .metal shader needs the same change here.
//
// Bindings (set 0, pushed per draw by VulkanRHI; must match its kBinding* constants):
//   0..3   vertex-stage buffers, slots 0..3     (Metal [[buffer(n)]] in a vertex function)
//   4..7   fragment-stage buffers, slots 0..3   (Metal [[buffer(n)]] in a fragment function)
//   8..11  fragment-stage textures, slots 0..3  (Metal [[texture(n)]])
//   12..   immutable samplers, standing in for Metal's constexpr samplers
// Buffers are std430 storage buffers; std430 lays the ShaderShared.h structs out as C++ does.
// Records with packed or 8/16-bit fields are read as uint words and unpacked by hand.

#ifndef SC_COMMON_GLSL
#define SC_COMMON_GLSL

// Each shader starts: #version 460, #extension GL_GOOGLE_include_directive : require, then this.
#include "ShaderShared.glsl"

#define VERTEX_BUFFER(slot) layout(std430, set = 0, binding = (slot))
#define FRAGMENT_BUFFER(slot) layout(std430, set = 0, binding = 4 + (slot))
#define FRAGMENT_TEXTURE(slot) layout(set = 0, binding = 8 + (slot))

layout(set = 0, binding = 12) uniform sampler sLinearClamp;      // linear, clamp, no mipmaps
layout(set = 0, binding = 13) uniform sampler sLinearMipClamp;   // linear with mipmaps, clamp
layout(set = 0, binding = 14) uniform sampler sLinearMipRepeat;  // linear with mipmaps, repeat
layout(set = 0, binding = 15) uniform sampler sMap;              // repeat, mipmaps, anisotropy 4
layout(set = 0, binding = 16) uniform sampler sDome;             // u repeats, v clamps, anisotropy 8
layout(set = 0, binding = 17) uniform sampler sCard;             // clamp to transparent black, anisotropy 8

#define M_PI_F 3.14159265358979323846

float saturate(float x) { return clamp(x, 0.0, 1.0); }
vec2 saturate(vec2 x) { return clamp(x, 0.0, 1.0); }
vec3 saturate(vec3 x) { return clamp(x, 0.0, 1.0); }
float log10(float x) { return log2(x) * 0.30102999566398120; }

vec3 srgbToLinear(vec3 c) {
    return mix(pow((c + 0.055) / 1.055, vec3(2.4)), c / 12.92, lessThanEqual(c, vec3(0.04045)));
}

// The four bytes of a word, as Metal's uchar4 reads them (little-endian: x is the lowest byte).
uvec4 bytes4(uint w) { return uvec4(w & 0xFFu, (w >> 8) & 0xFFu, (w >> 16) & 0xFFu, w >> 24); }

// A point outside the clip volume: the vertex is culled.
const vec4 kCulled = vec4(0.0, 0.0, 2.0, 1.0);

#endif
