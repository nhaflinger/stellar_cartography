// Prints each Solar System body's heliocentric position on a date, in ICRF (equatorial J2000)
// coordinates, AU: for comparing the engine's ephemeris with JPL Horizons (tools/ephem_check.py).
//
//     ephem_dump BUILD_DIR JD

#include <cstdio>
#include <cstdlib>

#include "data/SolarSystem.h"

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: ephem_dump BUILD_DIR JD\n");
        return 2;
    }
    sc::data::SolarSystem ss;
    if (!ss.load(argv[1])) {
        std::fprintf(stderr, "no solar_system.tsv in %s\n", argv[1]);
        return 1;
    }
    ss.update(std::atof(argv[2]));
    const auto& G = sc::data::kIcrsToGalactic;
    for (const auto& b : ss.bodies()) {
        // Galactic -> ICRS is the transpose.
        const sc::DVec3 g = b.posAu;
        const double x = G.m[0][0] * g.x + G.m[1][0] * g.y + G.m[2][0] * g.z;
        const double y = G.m[0][1] * g.x + G.m[1][1] * g.y + G.m[2][1] * g.z;
        const double z = G.m[0][2] * g.x + G.m[1][2] * g.y + G.m[2][2] * g.z;
        std::printf("%s\t%.10f\t%.10f\t%.10f\n", b.id.c_str(), x, y, z);
    }
    return 0;
}
