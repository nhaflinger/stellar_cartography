// The interface between surfaceVertex and surfaceFragment (Surface.metal's SurfaceOut). Define
// SURFACE_IO as out (vertex stage) or in (fragment stage) before including.

#ifndef SC_SURFACE_GLSL
#define SC_SURFACE_GLSL

layout(location = 0) SURFACE_IO vec3 vRel;  // camera-relative position on the quad (view ray direction)
layout(location = 1) flat SURFACE_IO vec3 vCenter;
layout(location = 2) flat SURFACE_IO float vRadius;
layout(location = 3) flat SURFACE_IO vec3 vColor;
layout(location = 4) flat SURFACE_IO float vFade;
layout(location = 5) flat SURFACE_IO float vRadiance;
layout(location = 6) flat SURFACE_IO float vCorona;
layout(location = 7) flat SURFACE_IO float vSeed;
layout(location = 8) flat SURFACE_IO vec3 vLimb;
layout(location = 9) flat SURFACE_IO vec3 vAxis;
layout(location = 10) flat SURFACE_IO float vGranScale;
layout(location = 11) flat SURFACE_IO float vGranContrast;
layout(location = 12) flat SURFACE_IO float vBeltLat;
layout(location = 13) flat SURFACE_IO vec2 vSpinCS;  // cos, sin of -spin: the rotation into the star's turning frame
layout(location = 14) flat SURFACE_IO float vActivity;
layout(location = 15) flat SURFACE_IO float vGranBlur;
// Granulation, per star rather than per pixel (see Surface.metal).
layout(location = 16) flat SURFACE_IO vec3 vGranOffA;
layout(location = 17) flat SURFACE_IO vec3 vGranOffB;
layout(location = 18) flat SURFACE_IO vec2 vGranW;
layout(location = 19) flat SURFACE_IO float vGranFine;
layout(location = 20) flat SURFACE_IO float vGranVisible;
layout(location = 21) flat SURFACE_IO uint vIid;

#endif
