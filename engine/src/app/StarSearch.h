#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "data/StarCatalog.h"
#include "data/StarInfo.h"

namespace sc {

// Finds stars by name for the star browser.
//
// Pattern rules (case-insensitive):
//   *  any run of characters,  ?  any one character.
//   Without either, the text may appear anywhere ("cen" = "*cen*").
// Searched per star: proper name, designation (Greek letters also as words, so "alpha cen" finds
// "α¹ Cen"), "HIP n", "HD n", and the constellation's full name ("orion" finds its stars).
// Results are ranked by what matched (the star's name, then its designation or catalogue number,
// then only its constellation), then proper-named stars first, then brighter (from Earth) first.
class StarSearch {
public:
    StarSearch(const data::StarCatalog& catalog, const std::vector<data::StarInfo>& info);

    // Star record indices matching pattern, best first, at most limit; total is set to the full
    // number of matches.
    std::vector<uint32_t> find(const std::string& pattern, size_t limit, size_t* total = nullptr) const;

    // True if text matches pattern (both already lower-case) with * and ? wildcards, anchored.
    static bool globMatch(const std::string& pattern, const std::string& text);

private:
    struct Entry {
        uint32_t index;
        std::vector<std::string> keys;  // lower-case searchable strings
        std::vector<uint8_t> tier;      // per key: 0 name, 1 designation / catalogue, 2 constellation
        bool named;
        float appMag;
    };
    std::vector<Entry> entries_;
};

}  // namespace sc
