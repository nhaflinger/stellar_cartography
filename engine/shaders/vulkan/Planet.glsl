// Shared by the Solar System body shaders (Planet.metal).

#ifndef SC_PLANET_GLSL
#define SC_PLANET_GLSL

// Equirectangular map coordinates of a body-fixed unit vector; derivatives taken across the
// longitude seam without the jump (the wrapped coordinate with the smaller change is used).
// Returns (dx, dy); uv out. Fragment stage only.
vec4 mapGrad(vec3 b, out vec2 uv) {
    const float lon = atan(b.y, b.x), lat = asin(clamp(b.z, -1.0, 1.0));
    uv = vec2(0.5 + lon * (0.5 / M_PI_F), 0.5 - lat * (1.0 / M_PI_F));
    const float u2 = fract(uv.x + 0.5);
    vec2 dx = vec2(dFdx(uv.x), dFdx(uv.y)), dy = vec2(dFdy(uv.x), dFdy(uv.y));
    const float dx2 = dFdx(u2), dy2 = dFdy(u2);
    if (abs(dx2) < abs(dx.x)) dx.x = dx2;
    if (abs(dy2) < abs(dy.x)) dy.x = dy2;
    return vec4(dx, dy);
}

#endif
