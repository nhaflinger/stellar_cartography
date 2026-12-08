#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#define SURFACE_IO out
#include "Surface.glsl"

// Port of surfaceVertex (Surface.metal): resolved stars, a camera-facing quad per star.

VERTEX_BUFFER(kSurfBufInstances) readonly buffer Instances { SurfaceInstance inst[]; };
VERTEX_BUFFER(kSurfBufUniforms) readonly buffer Uniforms { SurfaceUniforms u; };

float hash3(vec3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

const vec2 kQuadCorners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    const uint iid = uint(gl_InstanceIndex);
    const SurfaceInstance s = inst[iid];
    const vec3 C = vec3(s.centerX, s.centerY, s.centerZ);
    const float dist = length(C);
    const vec3 dir = C / dist;
    const vec3 up = abs(dir.z) < 0.99 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    const vec3 ax = normalize(cross(dir, up));
    const vec3 ay = cross(ax, dir);

    // Cover the corona out to 2.5 angular radii (capped short of 90 degrees).
    const float angR = asin(min(s.radius / dist, 0.9999));
    const float outer = min(angR * 2.5, 1.45);
    const float half_ = dist * tan(outer);

    const vec2 c = kQuadCorners[gl_VertexIndex];
    const vec3 p = C + (ax * c.x + ay * c.y) * half_;

    gl_Position = u.viewProj * vec4(p, 1.0);
    vRel = p;
    vCenter = C;
    vRadius = s.radius;
    vColor = vec3(s.colorR, s.colorG, s.colorB);
    vFade = s.fade;
    vRadiance = s.surfaceRadiance;
    vCorona = s.coronaStrength;
    vSeed = s.seed;
    vLimb = vec3(s.limbR, s.limbG, s.limbB);
    vAxis = vec3(s.axisX, s.axisY, s.axisZ);
    vGranScale = s.granScale;
    vGranContrast = s.granContrast;
    vBeltLat = s.beltLat;
    vSpinCS = vec2(cos(-s.spin), sin(-s.spin));
    vActivity = s.activity;
    vGranBlur = s.granBlur;
    {
        const float ph = s.granPhase;
        const float fa = fract(ph), ka = floor(ph), kb = floor(ph + 0.5);
        vGranOffA = vec3(hash3(vec3(ka, s.seed, 1.1)), hash3(vec3(2.3, ka, s.seed)), hash3(vec3(s.seed, 3.7, ka)));
        vGranOffB = vec3(hash3(vec3(kb, s.seed, 5.9)), hash3(vec3(6.1, kb, s.seed)), hash3(vec3(s.seed, 7.3, kb)));
        const float wA = 1.0 - abs(2.0 * fa - 1.0), wB = 1.0 - wA;
        vGranW = vec2(wA, wB) / sqrt(wA * wA + wB * wB);
        const float finePx = angR / u.pixelAngle / (16.0 * 2.7 * max(s.granScale, 1e-6));
        vGranFine = smoothstep(1.5, 3.0, finePx);
        // Cell size on screen at the disk centre.
        const float cellPx = angR / u.pixelAngle / (16.0 * max(s.granScale, 1e-6));
        vGranVisible = smoothstep(0.5, 1.0, cellPx);
    }
    vIid = iid;
}
