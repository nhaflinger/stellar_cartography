#pragma once

namespace sc {

enum class LabelMode { Off, Names, All };

inline const char* toString(LabelMode m) {
    switch (m) {
        case LabelMode::Off: return "off";
        case LabelMode::Names: return "names";
        case LabelMode::All: return "names + designations";
    }
    return "?";
}

}  // namespace sc
