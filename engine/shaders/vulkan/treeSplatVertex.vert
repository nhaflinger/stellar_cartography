#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of treeSplatVertex and splatOut (Stars.metal): an unopened subtree as a Gaussian blob of its
// light in the glow target, its spread as seen (at least about a pixel). One instance per splat.

VERTEX_BUFFER(kTreeBufPoints) readonly buffer Splats { TreeSplat splats[]; };
VERTEX_BUFFER(kTreeBufUniforms) readonly buffer Uniforms { TreeUniforms u; };

layout(location = 0) out vec2 vQ;      // in sigmas
layout(location = 1) out vec3 vColor;  // peak light

const vec2 kCorners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(-1, 1), vec2(1, -1), vec2(1, 1));

void main() {
    const TreeSplat s = splats[gl_InstanceIndex];
    const vec3 c = vec3(s.cx, s.cy, s.cz);
    const float sigma = s.sigma, flux1pc = s.flux;
    const vec3 rgb = vec3(s.r, s.g, s.b);
    const uint vid = uint(gl_VertexIndex);

    gl_Position = kCulled;
    vQ = vec2(0.0);
    vColor = vec3(0.0);
    vec4 clip = u.viewProj * vec4(c, 1.0);
    if (clip.w <= 0.0 || flux1pc <= 0.0) return;
    const float d2 = max(dot(c, c), 1e-12);
    const float rawSigmaPx = atan(sigma, sqrt(d2)) / u.pixelAngle;
    if (rawSigmaPx < 0.5) {
        // Smaller than a pixel of the (coarse, then smoothed) target: all its light in one pixel.
        clip.xy += kCorners[vid] * 0.5 * 2.0 / vec2(u.viewportWidth, u.viewportHeight) * clip.w;
        gl_Position = clip;
        vColor = min(rgb * (flux1pc / d2 * u.glowEnergy), 60000.0);
        return;
    }
    const float sigmaPx = min(rawSigmaPx, 4.0 * u.viewportHeight);
    const vec2 k = kCorners[vid] * 2.5;  // out to 2.5 sigmas (96 % of the light: scaled back up)
    clip.xy += k * sigmaPx * 2.0 / vec2(u.viewportWidth, u.viewportHeight) * clip.w;
    gl_Position = clip;
    vQ = k;
    const float peak = flux1pc / d2 * u.glowEnergy / (2.0 * M_PI_F * sigmaPx * sigmaPx * 0.9561);
    vColor = min(rgb * peak, 60000.0);
}
