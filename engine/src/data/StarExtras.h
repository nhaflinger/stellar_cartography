#pragma once

// Optional per-star metadata from `sc-pipeline enrich` (spec: docs/data-format.md, "Enrichment
// files"): SIMBAD facts, exoplanets and double-star pairs, keyed by record index. Every file is
// optional; a missing file leaves its part empty. Columns are found by header name, so new
// pipeline columns do not break older engines.

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sc::data {

struct SimbadInfo {
    std::string id;           // main identifier, e.g. "* alf Cen A" (as SIMBAD writes it)
    std::string otype;        // code, e.g. "BY*"
    std::string otypeLabel;   // e.g. "BY Dra Variable"
    std::string spType;
    float rvKms = NAN;        // radial velocity (+ receding)
    int nbref = 0;            // papers in SIMBAD's bibliography
    float teffK = NAN, logg = NAN, feH = NAN;  // latest published spectroscopic values
    std::string feHRef;       // bibcode of those values
    std::string gaiaDr3;
    std::string wds, wdsComp; // double-star system key and this star's component
    std::vector<std::string> names;    // proper names
    std::vector<std::string> aliases;  // readable identifiers, best first
};

struct Planet {
    int64_t hostIndex = -1;   // record index, -1 = host not in the build
    std::string name, host;
    std::string kind;         // planet | brown dwarf | free-floating planet | free-floating brown dwarf | exocomet
    std::string status;       // confirmed | candidate | controversial | ...
    std::string catalog;      // nasa | toi | exoplanet.eu
    std::string method, facility;
    int discYear = 0;
    double periodD = NAN, aAu = NAN, ecc = NAN, inclDeg = NAN;
    double radiusEarth = NAN, massEarth = NAN;
    std::string massKind;     // mass | msini | estimated
    double eqTempK = NAN, insolEarth = NAN, densityGcc = NAN;
    double radiusEstEarth = NAN, eqTempEstK = NAN;  // estimates where not measured (planet_classes.py)
    std::string sizeClass, tempClass, planetClass;  // "super-Earth", "warm", "warm super-Earth"
    std::string hostSpType;
    double hostTeffK = NAN, hostMassMsun = NAN, hostRadiusRsun = NAN;
    double hostX = NAN, hostY = NAN, hostZ = NAN, hostDistPc = NAN;  // Galactic, pc
};

struct DoublePair {
    std::string wds, selfComp, discoverer, pair;  // pair: "AB", "AC", "Ba,Bb" ...
    int lastObs = 0, nobs = 0;
    double sepArcsec = NAN, sepAu = NAN, paDeg = NAN;
    double mag1 = NAN, mag2 = NAN;
    bool optical = false;     // a chance alignment, not a physical pair
    double periodYr = NAN, aArcsec = NAN, aAu = NAN, ecc = NAN, inclDeg = NAN;
    int orbitGrade = 0;       // 1 definitive .. 5 indeterminate (0 = no orbit)
};

class StarExtras {
public:
    // Loads whichever of stars.simbad.tsv, planets.tsv, doubles.tsv exist in buildDir.
    void load(const std::string& buildDir, size_t recordCount);

    const SimbadInfo* simbad(uint32_t index) const;
    std::vector<const Planet*> planetsOf(uint32_t index) const;     // sorted by period
    std::vector<const DoublePair*> pairsOf(uint32_t index) const;   // sorted by separation
    // Records belonging to a WDS system, with their component letters.
    std::vector<std::pair<uint32_t, std::string>> systemMembers(const std::string& wds) const;

    const std::vector<Planet>& planets() const { return planets_; }
    bool hasSimbad() const { return !simbad_.empty(); }
    bool hasPlanets() const { return !planets_.empty(); }
    bool hasDoubles() const { return !pairs_.empty(); }

private:
    std::unordered_map<uint32_t, SimbadInfo> simbad_;
    std::vector<Planet> planets_;
    std::unordered_multimap<uint32_t, size_t> planetsByHost_;
    std::vector<DoublePair> pairs_;
    std::unordered_multimap<uint32_t, size_t> pairsByRecord_;
    std::unordered_multimap<std::string, uint32_t> membersByWds_;
};

}  // namespace sc::data
