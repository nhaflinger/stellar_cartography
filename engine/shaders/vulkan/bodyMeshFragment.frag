#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "Planet.glsl"

// Port of bodyMeshFragment (Planet.metal): Lambert with smooth normals, mapped by direction from
// the centre where the body has a map.

FRAGMENT_BUFFER(kPlanetBufInstance) readonly buffer Instance { PlanetInstance p; };
FRAGMENT_TEXTURE(kPlanetTexDay) uniform texture2D day;

layout(location = 0) in vec3 vRay;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vBody;
layout(location = 0) out vec4 outColor;

void main() {
    const uint flags = uint(p.axisZ.w);
    const vec3 d = normalize(vRay);
    // Map coordinates before any discard: derivatives need the whole quad.
    vec2 uv;
    const vec4 g = mapGrad(normalize(vBody), uv);
    // The Sun in front of this body hides it.
    if (p.occluder.w > 0.0) {
        const vec3 S = p.occluder.xyz;
        const float bs = dot(d, S);
        if (bs > 0.0 && dot(S, S) - bs * bs < p.occluder.w * p.occluder.w && bs < length(vRay)) discard;
    }
    vec3 albedo = p.color.rgb;
    if ((flags & kPlanetTexture) != 0u) albedo = textureGrad(sampler2D(day, sMap), uv, g.xy, g.zw).rgb;
    const float light = max(dot(normalize(vNormal), p.sunDir.xyz), 0.0);
    const float fade = p.axisY.w;
    outColor = vec4(albedo * (light * p.sunDir.w) * fade, fade);
}
