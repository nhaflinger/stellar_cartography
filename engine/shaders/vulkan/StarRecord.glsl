// data::StarRecord / SCST v1 record (20 bytes, 5 words): x, y, z, absMag, then r, g, b, flags.
// Mirrors StarRecord in Stars.metal. The buffer is the vertex stage's kStarBufRecords.

#ifndef SC_STAR_RECORD_GLSL
#define SC_STAR_RECORD_GLSL

VERTEX_BUFFER(kStarBufRecords) readonly buffer StarRecords { uint starWords[]; };

struct StarRecord {
    vec3 position;
    float absMag;
    uvec4 rgbFlags;  // r, g, b (sRGB-encoded hue), flags
};

StarRecord loadStar(uint i) {
    const uint w = i * 5u;
    StarRecord s;
    s.position = vec3(uintBitsToFloat(starWords[w]), uintBitsToFloat(starWords[w + 1u]), uintBitsToFloat(starWords[w + 2u]));
    s.absMag = uintBitsToFloat(starWords[w + 3u]);
    s.rgbFlags = bytes4(starWords[w + 4u]);
    return s;
}

#endif
