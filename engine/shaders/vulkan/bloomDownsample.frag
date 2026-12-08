#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of bloomDownsample (Post.metal): 13-tap downsample (Jimenez, "Next Generation Post
// Processing in Call of Duty: AW"), with the resolved disks' boost and the threshold.

FRAGMENT_TEXTURE(0) uniform texture2D src;
FRAGMENT_BUFFER(0) readonly buffer Uniforms { BloomUniforms u; };
FRAGMENT_BUFFER(1) readonly buffer Disks { BloomDisks disks; };

layout(location = 0) out vec4 outColor;

// A tap scaled by the disk boost where a resolved disk covers it (alpha = coverage).
vec3 tapBoost(vec2 uv, float boost) {
    const vec4 c = texture(sampler2D(src, sLinearClamp), uv);
    return c.rgb * (1.0 + (boost - 1.0) * c.a);
}

// Only the part of a pixel's luminance above `threshold` feeds the glow (hue kept); and
// optionally clamp it, so a single extremely bright pixel cannot flood the bloom.
vec3 clampLum(vec3 c, float maxL, float threshold) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    if (threshold > 0.0) {
        if (l <= threshold) return vec3(0.0);
        c *= (l - threshold) / l;
        l -= threshold;
    }
    if (maxL <= 0.0) return c;
    return l > maxL ? c * (maxL / l) : c;
}

void main() {
    const vec2 uv = gl_FragCoord.xy / vec2(u.dstWidth, u.dstHeight);
    const vec2 t = vec2(u.srcTexelWidth, u.srcTexelHeight);
    // Resolved disks glare by their real brightness (BloomDisks; see Post.metal).
    float boost = 1.0;
    const float aspect = u.dstWidth / u.dstHeight;
    for (int i = 0; i < int(disks.count); ++i) {
        const vec4 dk = vec4(disks.disk[i][0], disks.disk[i][1], disks.disk[i][2], disks.disk[i][3]);
        if (length((uv - dk.xy) * vec2(aspect, 1.0)) < 3.0 * dk.z + 0.02) boost = max(boost, dk.w);
    }
#define tap(p) clampLum(tapBoost((p), boost), u.maxLuminance, u.threshold)
    const vec3 a = tap(uv + t * vec2(-2, -2)), b = tap(uv + t * vec2(0, -2)), c = tap(uv + t * vec2(2, -2));
    const vec3 d = tap(uv + t * vec2(-2, 0)),  e = tap(uv),                   f = tap(uv + t * vec2(2, 0));
    const vec3 g = tap(uv + t * vec2(-2, 2)),  h = tap(uv + t * vec2(0, 2)),  i = tap(uv + t * vec2(2, 2));
    const vec3 j = tap(uv + t * vec2(-1, -1)), k = tap(uv + t * vec2(1, -1));
    const vec3 l = tap(uv + t * vec2(-1, 1)),  m = tap(uv + t * vec2(1, 1));
#undef tap
    const vec3 r = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
    outColor = vec4(min(r, 60000.0), 1.0);
}
