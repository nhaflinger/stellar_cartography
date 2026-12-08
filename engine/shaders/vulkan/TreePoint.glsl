// The star tree's points (Stars.metal's TreePoint and evalTreePoint), for treeStarVertex and
// treeGlowVertex. data::StarTreePoint is 8 bytes, 2 words: x | y << 16, then z | m << 16 | c << 24.

#ifndef SC_TREE_POINT_GLSL
#define SC_TREE_POINT_GLSL

VERTEX_BUFFER(kTreeBufPoints) readonly buffer Points { uint pointWords[]; };
VERTEX_BUFFER(kTreeBufDraw) readonly buffer Draw { TreeDraw dr; };
VERTEX_BUFFER(kTreeBufUniforms) readonly buffer Uniforms { TreeUniforms u; };
VERTEX_BUFFER(kTreeBufTable) readonly buffer Table { vec4 table[]; };

struct TreePointEval {
    vec4 clip;
    float flux;
    vec3 color;
};

TreePointEval evalTreePoint(uint vid) {
    const uint i = (dr.base + vid) * 2u;
    const uint w0 = pointWords[i], w1 = pointWords[i + 1u];
    const vec3 p = vec3(float(w0 & 0xFFFFu), float(w0 >> 16), float(w1 & 0xFFFFu));
    const uint m = (w1 >> 16) & 0xFFu, c = w1 >> 24;
    const vec3 rel = vec3(dr.originX, dr.originY, dr.originZ) + (p + 0.5) * dr.step;
    TreePointEval e;
    e.flux = table[m].w / max(dot(rel, rel), 1e-12);
    e.color = table[c].rgb;
    e.clip = u.viewProj * vec4(rel, 1.0);
    return e;
}

#endif
