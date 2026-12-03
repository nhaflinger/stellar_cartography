#pragma once

// Formatting and colours shared by the on-screen panels (star details, system).

#include <string>
#include <vector>

#include "render/TextRenderer.h"

namespace sc {

// Main-sequence mass (solar masses) from luminosity (solar units): piecewise mass-luminosity law.
float massFromLuminosity(float lsun);

std::string withCommas(long long n);
// Three significant figures, without exponents in the everyday range.
std::string sig3(double x);
// Parsecs and light years; AU or km close up.
std::string formatDistance(double pc);
// "~4.6 billion years" from Gyr.
std::string formatYears(double gyr);
// Word-wraps s to lines no wider than maxWidth.
std::vector<std::string> wrap(const TextRenderer& text, const std::string& s, float maxWidth);
// Wraps a list of items joined by sep, breaking only between items (an item too wide for a line
// is word-wrapped on its own), so "a  ·  b  ·  c" never splits inside an item.
std::vector<std::string> wrapItems(const TextRenderer& text, const std::string& s, float maxWidth,
                                   const std::string& sep = "  ·  ");

// A filled ring (ri = 0: a disc), drawn as one-pixel scanlines.
void fillAnnulus(TextRenderer& t, float cx, float cy, float ri, float ro, Rgba8 c);
// An arc of a circle from angle a0 to a1 (radians, clockwise on screen from +x), thickness th.
void strokeArc(TextRenderer& t, float cx, float cy, float r, float a0, float a1, float th, Rgba8 c);

namespace panel {
inline const Rgba8 kPanel{6, 12, 26, 236};
inline const Rgba8 kPlot{2, 6, 14, 255};
inline const Rgba8 kRule{70, 110, 180, 160};
inline const Rgba8 kHeading{255, 186, 110, 255};
inline const Rgba8 kKey{150, 175, 215, 255};
inline const Rgba8 kValue{225, 233, 248, 255};
inline const Rgba8 kBody{175, 192, 222, 255};
inline const Rgba8 kKind{255, 225, 185, 255};
inline const Rgba8 kAxis{120, 145, 190, 255};
inline const Rgba8 kRegion{105, 130, 175, 200};
inline const Rgba8 kCross{255, 186, 110, 90};
}  // namespace panel

}  // namespace sc
