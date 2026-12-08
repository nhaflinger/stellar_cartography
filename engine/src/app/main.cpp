// Stellar Cartography viewer: loads an SCST star file and renders it in a window.

#include <chrono>
#include <cmath>
#include <algorithm>
#include <optional>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "app/Hud.h"
#include "app/Reticle.h"
#include "app/BlackHoleDetails.h"
#include "app/BlackHoleSystems.h"
#include "app/BodyDetails.h"
#include "app/NebulaDetails.h"
#include "app/SolarBodies.h"
#include "app/StarDetails.h"
#include "app/SystemPanel.h"
#include "app/StarSearch.h"
#include "core/FrameClock.h"
#include "data/BlackHoles.h"
#include "data/ExoPlanets.h"
#include "data/Labels.h"
#include "data/StarCatalog.h"
#include "data/Nebulae.h"
#include "data/SkyDome.h"
#include "data/StarTree.h"
#include "data/StarExtras.h"
#include "data/StarInfo.h"
#include "platform/Platform.h"
#include "render/Camera.h"
#include "render/GridLayer.h"
#include "render/BlackHoleLens.h"
#include "render/LabelLayer.h"
#include "render/PlanetRenderer.h"
#include "render/FlightRibbon.h"
#include "render/LineRenderer.h"
#include "render/Picking.h"
#include "render/ResolvedStars.h"
#include "render/StarRenderer.h"
#include "render/TextRenderer.h"
#include "rhi/RHI.h"

#ifndef SC_DEFAULT_DATA
#define SC_DEFAULT_DATA "stars.scst"
#endif

using namespace sc;
namespace Key = platform::Key;

namespace {

constexpr float kClickSlop = 4.0f;
// Exposing for a nebula: its brightest texel's light after exposure (into the tone curve's
// shoulder, near white).
constexpr float kNebulaWhite = 1.6f;  // points of movement before a left press becomes a drag

struct Options {
    std::string dataPath = SC_DEFAULT_DATA;
    std::string screenshotPath;  // written after the last frame when --frames is given, or on P
    int frames = 0;              // 0 = run until closed
    bool vsync = true;
    bool fullscreen = false;
    bool showHelp = false;
    std::string startView = "sol";
    double zoom = 0;             // testing: start at this distance (pc) from the view's target
    double lookL = NAN, lookB = NAN;  // testing: look toward Galactic longitude, latitude (degrees)
    double targetX = NAN, targetY = NAN, targetZ = NAN;  // testing: orbit this point (parsecs)
    std::string select;          // star to select at startup (name, designation or "HIP n")
    bool gotoSelected = false;   // and start next to it
    float clickX = -1, clickY = -1;  // testing: simulate a click here (points) on frame 3
    bool doubleClick = false;
    float dragX = 0, dragY = 0;      // testing: --drag
    bool dragShift = false;          // testing: --pan (a shift-drag)
    std::string flyTo;           // testing: fly to this star (or point the scope at this nebula) on frame 3
    double magnify = 0;          // testing: then set the scope's magnification (frame 4)
    bool routeTravel = false;    // start with the plotted-route travel style (T toggles)
    double dateDays = NAN;       // --date: days since J2000.0 (default: now)
    std::string find;            // testing: run a star-browser search (results logged with SC_FRAME_LOG)
    std::vector<std::pair<int, char>> keys;  // testing: key presses "g@10,v@20" (key at frame)
};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

// Record index of the star called name (proper name, designation, "HIP n" or "HD n"), or kNoStar.
uint32_t findStar(const std::vector<data::StarInfo>& info, const std::string& name) {
    std::string want = lower(name);
    if (want == "sol" || want == "sun") want = "sol";
    for (uint32_t i = 0; i < info.size(); ++i) {
        const auto& s = info[i];
        if (lower(s.name) == want || lower(s.designation) == want ||
            (s.hip && "hip " + std::to_string(s.hip) == want) || (s.hd && "hd " + std::to_string(s.hd) == want))
            return i;
    }
    return kNoStar;
}

// Index of the nebula called name (its name, id or one of its aliases), or -1.
// Lower case, without spaces: "NGC 7293" and "ngc7293" are the same name.
std::string nameKey(const std::string& s) {
    std::string out;
    for (char c : s)
        if (c != ' ') out += char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

int findNebula(const data::Nebulae& nebulae, const std::string& name) {
    const std::string want = nameKey(name);
    for (size_t k = 0; k < nebulae.all().size(); ++k) {
        const data::Nebula& n = nebulae.all()[k];
        if (nameKey(n.name) == want || nameKey(n.id) == want) return int(k);
        for (size_t p = 0; p <= n.aliases.size();) {
            size_t e = n.aliases.find(',', p);
            if (e == std::string::npos) e = n.aliases.size();
            const std::string a = nameKey(n.aliases.substr(p, e - p));
            if (!a.empty() && a == want) return int(k);
            p = e + 1;
        }
    }
    return -1;
}

std::string withCommasSimple(size_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s;
}

// Stars within this distance of one another are taken to be one system (Proxima Centauri is
// ~0.063 pc from Alpha Centauri A).
constexpr double kSystemRadiusPc = 0.1;

// Stars within radius of p, nearest first, except `except`.
std::vector<uint32_t> starsNear(const data::StarCatalog& cat, const DVec3& p, double radius, uint32_t except) {
    std::vector<std::pair<double, uint32_t>> found;
    for (uint32_t j = 0; j < cat.stars.size(); ++j) {
        if (j == except) continue;
        const auto& s = cat.stars[j];
        if (s.flags & data::StarFlag::Body) continue;  // planets and moons are not companions
        double d = length(DVec3(double(s.x), double(s.y), double(s.z)) - p);
        if (d < radius) found.push_back({d, j});
    }
    std::sort(found.begin(), found.end());
    std::vector<uint32_t> out;
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

// Companions of star i: the rest of its system.
std::vector<uint32_t> companionsOf(const data::StarCatalog& cat, uint32_t i) {
    const auto& c = cat.stars[i];
    return starsNear(cat, DVec3(double(c.x), double(c.y), double(c.z)), kSystemRadiusPc, i);
}

// Close-approach distance for flying to a star: a few stellar radii out.
// A black hole's lens pass: its size, and its accretion flow's shape, heat and brightness.
LensTarget lensTargetFor(const data::BlackHole& h, const DVec3& position) {
    LensTarget t;
    t.position = position;
    t.rsPc = h.schwarzschildPc();
    t.discNormal = h.orbitNormal();
    // A disc is drawn out to a thousand Schwarzschild radii at most: beyond, it is too cool to see.
    const double outerRs = std::isfinite(h.discOuterAu) ? std::min(h.discOuterAu * data::kAuPc / t.rsPc, 1000.0) : 0.0;
    switch (h.disc) {
        case data::Disc::None: break;
        case data::Disc::Active:  // fed hard: inner disc at about 10 million K (X-rays)
            t.discKind = SC_LENS_DISC_THIN, t.discOuterRs = float(outerRs), t.discTemp = 1.0e7f, t.discRadiance = 60.0f;
            break;
        case data::Disc::Quiet:  // between outbursts: cool and dim
            t.discKind = SC_LENS_DISC_THIN, t.discOuterRs = float(outerRs), t.discTemp = 3.0e4f, t.discRadiance = 20.0f;
            break;
        case data::Disc::Faint:  // Sgr A*: a thin hot glow, about ten Schwarzschild radii across
            t.discKind = SC_LENS_DISC_GLOW, t.discOuterRs = 8.0f, t.discTemp = 6000.0f, t.discRadiance = 0.05f;
            break;
    }
    if (t.discKind == SC_LENS_DISC_THIN && !(t.discOuterRs > t.discInnerRs)) t.discKind = SC_LENS_DISC_NONE;
    return t;
}

double approachDistance(const data::StarCatalog& cat, uint32_t i) {
    double r = i < cat.physics.size() ? cat.physics[i].radiusRsun * data::kSolarRadiusPc : 1e-8;
    return 6.0 * r;
}

// Corner brackets around a selected star on screen.
void drawSelectionMarker(TextRenderer& text, const View& view, const DVec3& world, float radiusPx) {
    ScreenPoint p = projectToScreen(view, world, 0.05f);
    if (!p.visible) return;
    const float s = view.pixelScale;
    const float r = std::max(radiusPx, 4.0f * s) + 7.0f * s, len = 6.0f * s, t = std::max(1.0f, 1.25f * s);
    const Rgba8 c{255, 186, 110, 230};
    for (int sx : {-1, 1})
        for (int sy : {-1, 1}) {
            float cx = p.x + float(sx) * r, cy = p.y + float(sy) * r;
            float hx0 = std::min(cx, cx - float(sx) * len), hx1 = std::max(cx, cx - float(sx) * len);
            float vy0 = std::min(cy, cy - float(sy) * len), vy1 = std::max(cy, cy - float(sy) * len);
            text.addRect(hx0, cy - t * 0.5f, hx1, cy + t * 0.5f, c);
            text.addRect(cx - t * 0.5f, vy0, cx + t * 0.5f, vy1, c);
        }
}

// Days from J2000.0 (2000-01-01 12:00) to 00:00 UTC on a Gregorian date (Hinnant's algorithm).
double daysSinceJ2000(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long unixDays = long(era) * 146097 + doe - 719468;
    return double(unixDays) - 10957.5;  // 1970-01-01 -> 2000-01-01 12:00
}

void printUsage() {
    std::puts(
        "usage: stellar [--data FILE.scst] [--view sol|local|top|sun] [--fullscreen] [--no-vsync] [--show-help]\n"
        "               [--select STAR] [--goto STAR] [--fly STAR] [--travel reticle|route]\n"
        "               [--date YYYY-MM-DD] [--frames N] [--screenshot FILE.png]");
}

Options parseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                printUsage();
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--data") o.dataPath = next();
        else if (a == "--screenshot") o.screenshotPath = next();
        else if (a == "--frames") o.frames = std::stoi(next());
        else if (a == "--view") o.startView = next();
        else if (a == "--zoom") o.zoom = std::stod(next());
        else if (a == "--look") { std::sscanf(next().c_str(), "%lf,%lf", &o.lookL, &o.lookB); }
        else if (a == "--target") { std::sscanf(next().c_str(), "%lf,%lf,%lf", &o.targetX, &o.targetY, &o.targetZ); }
        else if (a == "--select") o.select = next();
        else if (a == "--fly") { o.flyTo = next(); }
        else if (a == "--magnify") { o.magnify = std::stod(next()); }
        else if (a == "--travel") {
            std::string v = next();
            if (v != "route" && v != "reticle") { printUsage(); std::exit(2); }
            o.routeTravel = v == "route";
        }
        else if (a == "--find") { o.find = next(); }
        else if (a == "--date") {
            int y = 0, m = 0, d = 0;
            std::string v = next();
            if (std::sscanf(v.c_str(), "%d-%d-%d", &y, &m, &d) != 3) { printUsage(); std::exit(2); }
            o.dateDays = daysSinceJ2000(y, m, d);
        }
        else if (a == "--keys") {
            std::string list = next();
            for (size_t p = 0; p < list.size();) {
                size_t e = list.find(',', p);
                std::string item = list.substr(p, e == std::string::npos ? std::string::npos : e - p);
                size_t at = item.find('@');
                if (at == 1) o.keys.push_back({std::stoi(item.substr(2)), item[0]});
                p = e == std::string::npos ? list.size() : e + 1;
            }
        }
        else if (a == "--goto") { o.select = next(); o.gotoSelected = true; }
        else if (a == "--pan") { o.dragShift = true; }
        else if (a == "--drag") {  // scripted left-button drag (points per frame) over frames 10-39
            if (std::sscanf(next().c_str(), "%f,%f", &o.dragX, &o.dragY) != 2) { printUsage(); std::exit(2); }
        }
        else if (a == "--double-click") { o.doubleClick = true; o.clickX = std::stof(next()); o.clickY = std::stof(next()); }
        else if (a == "--click") { o.clickX = std::stof(next()); o.clickY = std::stof(next()); }
        else if (a == "--no-vsync") o.vsync = false;
        else if (a == "--fullscreen") o.fullscreen = true;
        else if (a == "--show-help") o.showHelp = true;
        else if (a == "-h" || a == "--help") { printUsage(); printControls(); std::exit(0); }
        else { std::fprintf(stderr, "unknown argument: %s\n", a.c_str()); printUsage(); std::exit(2); }
    }
    return o;
}

OrbitCamera::State presetView(char which) {
    OrbitCamera::State s;
    switch (which) {
        case '2': s.distance = 300.0; s.pitch = 0.45; s.yaw = -2.2; break;   // local bubble
        case '3': s.distance = 900.0; s.pitch = 1.55; s.yaw = -kPi / 2; break;  // top-down on the plane
        case '4': s.distance = 1.2e-7; s.pitch = 0.15; s.yaw = -2.2; break;   // the Sun, ~5 solar radii out
        default: break;                                                         // Sol, 12 pc out
    }
    return s;
}

// Nebulae's names, at their cards; and the image's credit under a card that fills much of the
// view (the observatories' licences ask for a visible credit).
// Returns each drawn name's rectangle and nebula index: clicking a name selects the nebula.
std::vector<std::pair<ScreenRect, int>> drawNebulaLabels(TextRenderer& text, const View& view, const data::Nebulae& nebulae,
                                                         const std::vector<ScreenRect>& blocked) {
    std::vector<std::pair<ScreenRect, int>> names;
    auto clear = [&](const std::string& s, float x, float y) {
        const ScreenRect r{x, y - text.font().ascent, x + text.measure(s), y + text.font().descent};
        return std::none_of(blocked.begin(), blocked.end(), [&](const ScreenRect& b) { return b.overlaps(r); });
    };
    const Rgba8 kName{236, 172, 212, 255}, kGalaxyName{232, 214, 170, 235}, kCredit{180, 160, 190, 220};
    for (const data::Nebula& n : nebulae.all()) {
        if (StarRenderer::nebulaFade(n, view.eye) < 0.3f) continue;
        const ScreenPoint c = projectToScreen(view, n.center, 0.1f);
        if (!c.visible) continue;
        const double d = length(n.center - view.eye);
        const float halfPx = float(length(n.halfUp) / d / std::tan(0.5 * view.fovY) * 0.5 * view.height);
        const float gap = 6.0f * view.pixelScale;
        const float y = halfPx < 40.0f * view.pixelScale ? c.y + halfPx + gap + 12.0f * view.pixelScale
                                                          : std::max(c.y - halfPx * 0.8f, 80.0f * view.pixelScale);
        const float x = c.x - 0.5f * text.measure(n.name);
        if (clear(n.name, x, y)) {
            text.addText(n.name, x, y, n.galaxy ? kGalaxyName : kName);
            names.push_back({ScreenRect{x, y - text.font().ascent, x + text.measure(n.name), y + text.font().descent},
                             int(&n - nebulae.all().data())});
        }
        if (halfPx > 0.15f * float(view.height)) {
            const std::string credit = "Image: " + n.credit;
            const float yc = std::min(c.y + halfPx * 0.8f, float(view.height) - 70.0f * view.pixelScale);
            if (clear(credit, c.x - 0.5f * text.measure(credit), yc)) text.addText(credit, c.x - 0.5f * text.measure(credit), yc, kCredit);
        }
    }
    return names;
}

// Brighten faint stars as the camera pulls back, so large regions stay readable.
float autoGain(double distance, bool enabled) {
    if (!enabled) return 0.0f;
    // At most 2.5 magnitudes: at more, the zoomed-out views (2, 3) drown in bloom.
    constexpr float kRate = 0.5f * 0.45f * 5.0f, kMax = 2.5f;
    return std::min(kRate * float(std::log10(std::max(distance, 10.0) / 10.0)), kMax);
}

using DrawFn = std::function<void(rhi::CommandList&, rhi::Texture*)>;

void saveScreenshot(rhi::Device& device, const DrawFn& draw, const View& view, rhi::PixelFormat format,
                    const std::string& path) {
    auto target = device.createTexture({.width = view.width, .height = view.height, .format = format,
                                        .usage = rhi::TextureUsage::RenderTarget, .debugName = "screenshot"});
    {
        auto cmd = device.beginCommandList();
        draw(*cmd, target.get());
        cmd->commit();
        cmd->waitUntilCompleted();
    }
    std::vector<uint8_t> pixels(size_t(view.width) * view.height * 4);
    device.readTexture(target.get(), pixels.data(), size_t(view.width) * 4);
    if (platform::writePNG(path, view.width, view.height, pixels.data(), size_t(view.width) * 4))
        std::printf("saved %s (%ux%u)\n", path.c_str(), view.width, view.height);
    else
        std::fprintf(stderr, "failed to write %s\n", path.c_str());
}

int run(const Options& opt) {
    auto catalog = data::loadStarCatalog(opt.dataPath);
    std::printf("loaded %zu stars from %s\n", catalog.stars.size(), opt.dataPath.c_str());

    auto window = platform::Window::create({.fullscreen = opt.fullscreen});
    auto device = rhi::createDevice(rhi::defaultBackend());
    std::printf("GPU: %s\n", device->name().c_str());
    // Metal: one library; Vulkan: a directory of SPIR-V shaders, one per entry point.
    device->loadShaderLibrary(platform::executableDirectory() +
                              (device->backend() == rhi::Backend::Metal ? "/shaders.metallib" : "/shaders"));

    const auto outputFormat = rhi::PixelFormat::BGRA8Unorm_sRGB;
    auto swapchain = device->createSwapchain({.nativeSurface = window->nativeSurface(),
                                              .width = window->pixelWidth(),
                                              .height = window->pixelHeight(),
                                              .format = outputFormat,
                                              .vsync = opt.vsync});

    data::StarTree starTree;  // outlives the renderer, which streams from it
    StarRenderer renderer(*device, outputFormat);
    // SC_EMISSION=strength scales the dome's hydrogen glow, for tuning.
    if (const char* e = std::getenv("SC_EMISSION")) renderer.settings.emissionStrength = std::strtof(e, nullptr);
    // SC_SKY_PHOTO="gain,contrast,ref" tunes the Milky Way's photographic look.
    if (const char* e = std::getenv("SC_SKY_PHOTO"))
        std::sscanf(e, "%f,%f,%f", &renderer.settings.skyPhotoGain, &renderer.settings.skyPhotoContrast, &renderer.settings.skyPhotoRef);
    // SC_NEBULA=strength scales the nebula cards, for tuning.
    if (const char* e = std::getenv("SC_NEBULA")) renderer.settings.nebulaStrength = std::strtof(e, nullptr);
    // SC_NEBULA_OCCLUSION=0..1: how much of the glow behind a nebula it hides, for tuning.
    if (const char* e = std::getenv("SC_NEBULA_OCCLUSION")) renderer.settings.nebulaOcclusion = std::strtof(e, nullptr);
    // SC_BLOOM="strength,falloff,threshold" overrides the glow for tuning.
    if (const char* b = std::getenv("SC_BLOOM"))
        std::sscanf(b, "%f,%f,%f", &renderer.settings.bloomStrength, &renderer.settings.bloomFalloff,
                    &renderer.settings.bloomThreshold);
    const std::string buildDir = opt.dataPath.substr(0, opt.dataPath.find_last_of('/') + 1);
    auto starInfo = data::loadStarInfo(buildDir + "stars.info.tsv");
    if (starInfo.size() != catalog.stars.size()) {
        if (!starInfo.empty()) std::fprintf(stderr, "warning: stars.info.tsv does not match the catalogue; ignored\n");
        starInfo.clear();
    }
    // The date: now, or --date. Star surfaces evolve by it (spots, activity cycles, granules) and
    // the Solar System's bodies are placed by it; it runs on in real time.
    const double startDays = std::isnan(opt.dateDays)
                                 ? std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() / 86400.0 - 10957.5
                                 : opt.dateDays;
    // The Sun's planets, dwarf planets, minor bodies and moons (sc-pipeline enrich), appended to
    // the catalogue after the stars.
    // Optional enrichment (sc-pipeline enrich): SIMBAD facts, planets, double stars.
    data::StarExtras extras;
    extras.load(opt.dataPath.substr(0, opt.dataPath.find_last_of('/') + 1), catalog.stars.size());
    data::SolarSystem solarSystem;
    data::ExoPlanets exoplanets;
    SolarBodies bodies;
    if (solarSystem.load(buildDir)) {
        bodies.attach(solarSystem, catalog, starInfo, data::kJ2000Jd + startDays);
        std::printf("loaded %zu Solar System bodies\n", bodies.count());
        // Exoplanets around their stars (after the Solar System's bodies, also moving records).
        if (exoplanets.build(buildDir, extras, catalog)) {
            bodies.attachExoplanets(exoplanets, catalog, starInfo, data::kJ2000Jd + startDays);
            std::printf("placed %zu exoplanets around their stars\n", exoplanets.size());
        }
    }
    // Black holes (sc-pipeline enrich --only blackholes), and the dormant ones' companion stars,
    // after the bodies: moving records too (the companions orbit).
    data::BlackHoles blackHoleData;
    BlackHoleSystems blackHoles;
    if (blackHoleData.load(buildDir)) {
        blackHoles.attach(blackHoleData, catalog, starInfo, data::kJ2000Jd + startDays);
        std::printf("loaded %zu black holes\n", blackHoleData.all().size());
    }
    const uint32_t movingFirst = !bodies.empty() ? bodies.first() : !blackHoles.empty() ? blackHoles.first() : UINT32_MAX;
    renderer.setCatalog(catalog, movingFirst);
    data::Nebulae nebulae;  // outlives the renderer's use of it
    if (nebulae.load(buildDir)) {
        renderer.setNebulae(nebulae, buildDir);
        std::printf("nebulae: %zu\n", nebulae.all().size());
    }
    // Gaia's stars that the catalogue lacks, as points (sc-pipeline enrich --only gaia).
    if (std::ifstream(buildDir + "gaia_stars.scst")) {
        try {
            const auto field = data::loadStarCatalog(buildDir + "gaia_stars.scst");
            renderer.setFieldStars(field);
            std::printf("loaded %zu Gaia stars as points\n", field.stars.size());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "warning: %s\n", e.what());
        }
    }
    // SC_GAIA_TINT=1 starts with them tinted green (K cycles on / tinted / off).
    if (const char* e = std::getenv("SC_GAIA_TINT")) renderer.settings.fieldTint = std::atoi(e) != 0;
    // SC_GAIA=0 starts with them hidden.
    if (const char* e = std::getenv("SC_GAIA")) renderer.settings.fieldStars = std::atoi(e) != 0;
    if (data::SkyDome dome; dome.load(buildDir + "sky_dome.scsk")) {
        renderer.setSkyDome(dome);
        std::printf("sky dome: %ux%u (stars fainter than G = %.1f)\n", dome.width, dome.height, double(dome.magMin));
    }
    // Gaia DR4's fainter stars, streamed (sc-pipeline star-tree). Experimental: SC_TREE=1 turns them
    // on (they then replace the dome's starlight); SC_TREE_BUDGET=points per frame.
    if (const char* e = std::getenv("SC_TREE"); e && std::atoi(e) != 0 && starTree.load(buildDir + "star_tree/")) {
        renderer.setStarTree(starTree);
        if (const char* f = std::getenv("SC_TREE_STAR_FLUX")) renderer.settings.treeStarFlux = std::strtof(f, nullptr);
        // SC_TREE_GLOW="from,to": the distances from the Sun over which its glow replaces the dome.
        if (const char* g = std::getenv("SC_TREE_GLOW")) std::sscanf(g, "%f,%f", &renderer.settings.treeGlowFrom, &renderer.settings.treeGlowTo);
        if (const char* a = std::getenv("SC_TREE_CELL_DEG")) renderer.starTree()->maxCellAngle = std::strtod(a, nullptr) * 3.14159265358979 / 180.0;
        if (const char* b = std::getenv("SC_TREE_BUDGET")) renderer.starTree()->pointBudget = uint32_t(std::strtod(b, nullptr));
        if (const char* g = std::getenv("SC_TREE_GLOW_POINTS")) renderer.starTree()->glowPointBudget = uint64_t(std::strtod(g, nullptr));
        std::printf("star tree: %llu stars in %zu nodes\n", (unsigned long long)starTree.pointCount(), starTree.nodes.size());
    }

    std::vector<data::StarLabel> labels;
    std::string labelsPath = opt.dataPath.substr(0, opt.dataPath.find_last_of('/') + 1) + "labels.tsv";
    try {
        labels = data::loadLabels(labelsPath);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "warning: no labels (%s)\n", e.what());
    }
    for (auto& l : bodies.labels()) labels.push_back(std::move(l));
    for (uint32_t k = 0; k < blackHoles.count(); ++k) {
        const uint32_t i = blackHoles.first() + k;
        data::StarLabel l;
        l.index = i;
        if (blackHoles.isHole(i)) l.name = starInfo[i].name;  // named wherever in view
        l.designation = starInfo[i].designation;
        l.spectralType = starInfo[i].spectralType;
        l.distPc = float(blackHoles.hole(blackHoles.holeOf(i)).distPc);
        labels.push_back(std::move(l));
    }
    LabelLayer labelLayer(catalog, std::move(labels));
    std::printf("loaded %zu labels\n", labelLayer.labelCount());
    StarDetailsPanel details(catalog);
    BodyDetailsPanel bodyDetails;
    BlackHoleDetailsPanel holeDetails;
    LensTarget lensTarget;  // this frame's (the renderer keeps a pointer)
    NebulaDetailsPanel nebulaDetails;
    SystemPanel systemPanel;
    auto codepoints = labelLayer.codepoints();
    {
        std::set<uint32_t> extra;
        auto addAll = [&](const std::string& str) {
            for (size_t i = 0; i < str.size();) extra.insert(nextCodepoint(str, i));
        };
        for (const auto& s : starInfo) {
            addAll(s.name);
            addAll(s.designation);
            addAll(s.spectralType);
        }
        for (uint32_t cp : StarDetailsPanel::codepoints()) extra.insert(cp);
        for (uint32_t cp : SystemPanel::codepoints()) extra.insert(cp);
        for (uint32_t cp : BodyDetailsPanel::codepoints()) extra.insert(cp);
        for (uint32_t cp : NebulaDetailsPanel::codepoints()) extra.insert(cp);
        for (const auto& n : nebulae.all())
            for (const std::string* str : {&n.name, &n.aliases, &n.kind, &n.credit, &n.licence, &n.distRef, &n.description})
                addAll(*str);
        for (const auto& b : solarSystem.bodies()) addAll(b.source);
        for (const auto& p : extras.planets()) {
            addAll(p.name);
            addAll(p.host);
        }
        for (uint32_t i = 0; i < catalog.stars.size(); ++i)
            if (const auto* sb = extras.simbad(i)) {
                for (const auto& n : sb->names) addAll(n);
                for (const auto& a : sb->aliases) addAll(a);
                addAll(sb->spType);
                addAll(sb->otypeLabel);
            }
        codepoints.insert(codepoints.end(), extra.begin(), extra.end());
    }
    for (uint32_t cp : GridLayer::codepoints()) codepoints.push_back(cp);
    for (uint32_t cp : hudCodepoints()) codepoints.push_back(cp);
    TextRenderer text(*device, outputFormat, platform::rasterizeFont("", 12.5f * window->contentScale(), codepoints));
    LineRenderer lines(*device, outputFormat);
    PlanetRenderer planets(*device, rhi::PixelFormat::RGBA16Float);
    renderer.planets = &planets;
    FlightRibbon ribbon(*device, outputFormat);
    GridLayer grid;

    OrbitCamera camera;
    camera.goal = presetView(opt.startView == "local" ? '2' : opt.startView == "top" ? '3'
                             : opt.startView == "sun"   ? '4' : '1');
    if (opt.zoom > 0) camera.goal.distance = opt.zoom;  // testing
    if (!std::isnan(opt.targetZ)) camera.goal.target = {opt.targetX, opt.targetY, opt.targetZ};  // testing
    if (!std::isnan(opt.lookL)) {  // testing: look from the target toward (l, b)
        camera.goal.yaw = (opt.lookL + 180.0) * kPi / 180.0;
        camera.goal.pitch = -opt.lookB * kPi / 180.0;
    }
    camera.snap();
    // The auto-gain lifts the sparse catalogue stars seen from afar. With the star tree the sky is
    // full of real stars at every distance, so it starts off (X still turns it on).
    bool autoGainOn = !renderer.hasStarTree();
    float autoGainWeight = 1.0f;  // eases to 0 while the view is held on a nebula
    ResolvedStars resolved;
    // Magnetically active stars (heavily spotted on close approach): SIMBAD's flare-star, BY Dra,
    // RS CVn and T Tauri types, or a K/M dwarf with emission lines ("e", e.g. Proxima's M5.5Ve).
    resolved.active.assign(catalog.stars.size(), 0);
    for (uint32_t i = 0; i < catalog.stars.size(); ++i) {
        if (bodies.isBody(i)) continue;
        const data::SimbadInfo* sb = extras.simbad(i);
        if (sb && (sb->otype == "BY*" || sb->otype == "Fl*" || sb->otype == "Er*" || sb->otype == "RS*" || sb->otype == "TT*")) {
            resolved.active[i] = 1;
            continue;
        }
        std::string sp = sb && !sb->spType.empty() ? sb->spType : i < starInfo.size() ? starInfo[i].spectralType : "";
        if (sp.rfind("d", 0) == 0 || sp.rfind("sd", 0) == 0) sp = sp.substr(sp[0] == 's' ? 2 : 1);
        if (!sp.empty() && (sp[0] == 'K' || sp[0] == 'M') && sp.find('e', 1) != std::string::npos &&
            sp.find('I') == std::string::npos)  // not a giant
            resolved.active[i] = 1;
    }
    if (std::getenv("SC_FRAME_LOG"))
        std::fprintf(stderr, "active stars: %zu\n", size_t(std::count(resolved.active.begin(), resolved.active.end(), 1)));
    uint32_t selected = kNoStar;
    int selectedNebula = -1;  // a nebula, selected instead of a star (never both)
    uint32_t lastApproach = kNoStar;  // destination of the last reticle approach
    uint32_t companionsFor = kNoStar;  // selection the companion list below was built for
    uint32_t follow = kNoStar;         // a moving body the camera rides along with (travelled to)
    std::vector<uint32_t> companions;
    auto starPos = [&](uint32_t i) {
        if (bodies.isBody(i)) return bodies.positionPc(i);
        if (blackHoles.owns(i)) return blackHoles.positionPc(i);
        const auto& s = catalog.stars[i];
        return DVec3(double(s.x), double(s.y), double(s.z));
    };
    if (!opt.select.empty()) {
        selected = findStar(starInfo, opt.select);
        for (size_t k = 0; k < blackHoles.all().size(); ++k)  // a black hole before a star of its name (Cygnus X-1)
            if (blackHoles.hole(int(k)).name == opt.select) selected = blackHoles.recordOf(int(k));
        if (selected == kNoStar) selectedNebula = findNebula(nebulae, opt.select);
        if (selected == kNoStar && selectedNebula < 0) std::fprintf(stderr, "no star or nebula called '%s'\n", opt.select.c_str());
        else if (opt.gotoSelected && selected != kNoStar) {  // a nebula: use C (--keys C@N)
            camera.goal.target = starPos(selected);
            camera.goal.distance = opt.zoom > 0                     ? opt.zoom
                                   : blackHoles.isHole(selected) ? blackHoles.approachDistancePc(blackHoles.holeOf(selected))
                                                                 : approachDistance(catalog, selected);
            camera.snap();
            if (bodies.isBody(selected) || blackHoles.owns(selected)) follow = selected;
        }
    }
    // Star browser.
    const StarSearch starSearch(catalog, starInfo);
    struct BrowserRow {
        uint32_t star = kNoStar;
        int nebula = -1;
    };
    std::vector<BrowserRow> browserResults;  // what each browser row is
    window->setBrowserColumns("Find a Star or Nebula", {"Name", "Designation", "Constellation", "Type", ">Distance", ">Mag"});
    auto showBrowserResults = [&](const std::string& query) {
        constexpr size_t kMaxRows = 500;
        size_t total = 0;
        browserResults.clear();
        std::vector<std::vector<std::string>> rows;
        // Nebulae first (there are few, and their names are what is being looked for): by name,
        // id or alias.
        {
            std::string p = nameKey(query);
            if (!p.empty() && p.find_first_of("*?") == std::string::npos) p = "*" + p + "*";
            for (size_t k = 0; !p.empty() && k < nebulae.all().size(); ++k) {
                const data::Nebula& n = nebulae.all()[k];
                std::vector<std::string> keys{nameKey(n.name), nameKey(n.id), nameKey(n.kind)};
                for (size_t a = 0; a <= n.aliases.size();) {
                    size_t e = n.aliases.find(',', a);
                    if (e == std::string::npos) e = n.aliases.size();
                    keys.push_back(nameKey(n.aliases.substr(a, e - a)));
                    a = e + 1;
                }
                if (std::none_of(keys.begin(), keys.end(), [&](const std::string& key) { return StarSearch::globMatch(p, key); }))
                    continue;
                browserResults.push_back({kNoStar, int(k)});
                const double ly = n.distPc * 3.261563777;
                char dist[32], mag[16] = "";
                std::snprintf(dist, sizeof dist, "%.0f ly", ly);
                if (n.vmag > 0) std::snprintf(mag, sizeof mag, "%.1f", double(n.vmag));
                std::string aliases = n.aliases;
                for (size_t c = 0; (c = aliases.find(',', c)) != std::string::npos; c += 2) aliases.replace(c, 1, ", ");
                rows.push_back({n.name, aliases, "", n.kind, dist, mag});
                ++total;
            }
        }
        size_t starTotal = 0;
        for (uint32_t i : starSearch.find(query, kMaxRows - rows.size(), &starTotal)) browserResults.push_back({i, -1});
        total += starTotal;
        for (const BrowserRow& r : browserResults) {
            if (r.star == kNoStar) continue;
            const uint32_t i = r.star;
            const data::StarInfo* s = i < starInfo.size() ? &starInfo[i] : nullptr;
            double ly = length(starPos(i)) * 3.261563777;
            char dist[32] = "", mag[16] = "";
            if (bodies.isBody(i) && !bodies.isExoplanet(i)) std::snprintf(dist, sizeof dist, "%.2f AU", length(starPos(i)) / data::kAuPc);
            else if (ly > 0) std::snprintf(dist, sizeof dist, ly < 100 ? "%.2f ly" : "%.0f ly", ly);
            if (s && !std::isnan(s->appMag)) std::snprintf(mag, sizeof mag, "%.2f", s->appMag);
            rows.push_back({s && !s->name.empty() ? s->name : starDisplayName(s, i), s ? s->designation : "",
                            s ? constellationName(s->constellation) : "", s ? s->spectralType : "", dist, mag});
        }
        std::string status = query.empty() ? ""
                             : total == 0  ? "No matches"
                             : total > rows.size()
                                 ? withCommasSimple(total) + " matches, showing the first " + std::to_string(rows.size())
                                 : withCommasSimple(total) + (total == 1 ? " match" : " matches");
        if (!rows.empty()) status += "   ·   Return or double-click: fly there";
        window->setBrowserResults(rows, status);
        if (std::getenv("SC_FRAME_LOG")) {
            std::fprintf(stderr, "find '%s': %s\n", query.c_str(), status.c_str());
            for (size_t k = 0; k < rows.size() && k < 12; ++k)
                std::fprintf(stderr, "  %-22s %-14s %-18s %-10s %12s %6s\n", rows[k][0].c_str(), rows[k][1].c_str(),
                             rows[k][2].c_str(), rows[k][3].c_str(), rows[k][4].c_str(), rows[k][5].c_str());
        }
    };
    if (!opt.find.empty()) {
        window->showBrowser(true);
        showBrowserResults(opt.find);
    }

    bool reticleTravel = !opt.routeTravel;
    double approachStart = 0;  // distance to the star when the reticle approach began
    std::string regionName, regionDetail;  // the approach's first-stage readout
    auto flyToStar = [&](uint32_t i) {
        follow = bodies.isBody(i) || blackHoles.owns(i) ? i : kNoStar;
        if (blackHoles.isHole(i)) {
            // A black hole: stop where its lensing (or its disc) fills a fair part of the view.
            const int h = blackHoles.holeOf(i);
            const double d = blackHoles.approachDistancePc(h);
            std::vector<DVec3> members;
            if (blackHoles.hole(h).hasCompanion()) members.push_back(starPos(i + 1));
            const double extent = members.empty() ? 0.0 : length(members[0] - starPos(i));
            approachStart = length(starPos(i) - camera.eye());
            if (reticleTravel) {
                lastApproach = i;
                regionName = blackHoles.hole(h).name + (members.empty() ? " vicinity" : " system");
                regionDetail = members.empty() ? "" : "black hole and its star";
                camera.approach(starPos(i), d, extent > 0 ? extent * 1.15 : 0.0);
            } else {
                camera.flyTo(starPos(i), d, members, 0.0);
            }
            return;
        }
        if (bodies.isExoplanet(i)) {
            // An exoplanet's system: its star and the star's other planets.
            const data::ExoPlanets& exo = *bodies.exoplanets();
            const size_t k = bodies.exoIndex(i);
            std::vector<DVec3> members{exo.hostPc(k)};
            for (size_t j : exo.siblings(k)) members.push_back(exo.positionPc(j));
            double extent = 0;
            for (const DVec3& p : members) extent = std::max(extent, length(p - starPos(i)));
            if (reticleTravel) {
                approachStart = length(starPos(i) - camera.eye());
                lastApproach = i;
                const data::Planet& p = *exo.body(k).planet;
                const size_t n = members.size();
                regionName = p.host + " system";
                regionDetail = std::to_string(n) + (n == 1 ? " planet" : " planets");
                camera.approach(starPos(i), approachDistance(catalog, i), extent * 1.15);
            } else {
                camera.flyTo(starPos(i), approachDistance(catalog, i), members, bodies.radiusPc(i));
            }
            return;
        }
        if (bodies.isBody(i)) {
            // A planet's system is its moons; a moon's, its planet's.
            const data::Body& b = bodies.body(i);
            const data::Body& sys = b.parent >= 0 ? solarSystem.body(size_t(b.parent)) : b;
            std::vector<DVec3> members;
            if (&sys != &b) members.push_back(starPos(bodies.recordOf(sys)));
            for (int m : sys.moons)
                if (bodies.recordOf(m) != i) members.push_back(starPos(bodies.recordOf(m)));
            double extent = 0;
            for (const DVec3& p : members) extent = std::max(extent, length(p - starPos(i)));
            if (reticleTravel) {
                approachStart = length(starPos(i) - camera.eye());
                lastApproach = i;
                regionName = sys.name + (sys.moons.empty() ? " vicinity" : " system");
                regionDetail = sys.moons.empty() ? "" : std::to_string(sys.moons.size()) + (sys.moons.size() == 1 ? " moon" : " moons");
                camera.approach(starPos(i), approachDistance(catalog, i), extent > 0 ? extent * 1.15 : 0.0);
            } else {
                camera.flyTo(starPos(i), approachDistance(catalog, i), members, bodies.radiusPc(i));
            }
            return;
        }
        if (reticleTravel) {
            approachStart = length(starPos(i) - camera.eye());
            lastApproach = i;
            // Stage 1 frames the star's system: its companions' extent, named after the system's
            // brightest member. A lone star gets a region sized by the camera (radius 0).
            const auto members = companionsOf(catalog, i);
            double extent = 0;
            uint32_t brightest = i;
            for (uint32_t j : members) {
                extent = std::max(extent, length(starPos(j) - starPos(i)));
                if (catalog.stars[j].absMag < catalog.stars[brightest].absMag) brightest = j;
            }
            const size_t nPlanets = extras.planetsOf(i).size() + ((catalog.stars[i].flags & data::StarFlag::Sun) ? solarSystemPlanets().size() : 0);
            auto nameOf = [&](uint32_t k) { return starDisplayName(k < starInfo.size() ? &starInfo[k] : nullptr, k); };
            regionDetail.clear();
            if (!members.empty()) regionDetail = std::to_string(members.size() + 1) + " stars";
            if (nPlanets)
                regionDetail += (regionDetail.empty() ? "" : "  ·  ") + std::to_string(nPlanets) + (nPlanets == 1 ? " planet" : " planets");
            regionName = nameOf(brightest) + (members.empty() && !nPlanets ? " vicinity" : " system");
            camera.approach(starPos(i), approachDistance(catalog, i), extent > 0 ? extent * 1.15 : 0.0);
            return;
        }
        double radius = i < catalog.physics.size() ? double(catalog.physics[i].radiusRsun) * data::kSolarRadiusPc : 0.0;
        // Landmarks to take in on the approach: the rest of the destination's system.
        std::vector<DVec3> landmarks;
        for (uint32_t j : companionsOf(catalog, i)) {
            landmarks.push_back(starPos(j));
            if (std::getenv("SC_FRAME_LOG"))
                std::fprintf(stderr, "companion %s at %.0f AU\n", starDisplayName(j < starInfo.size() ? &starInfo[j] : nullptr, j).c_str(),
                             length(starPos(j) - starPos(i)) * 206264.8);
        }
        // Swing past the brightest close companion (within ~2,000 AU) on the way in.
        std::optional<DVec3> flyby;
        float bestMag = 1e9f;
        for (uint32_t j : companionsOf(catalog, i)) {
            if (length(starPos(j) - starPos(i)) > 0.01 || catalog.stars[j].absMag >= bestMag) continue;
            bestMag = catalog.stars[j].absMag;
            flyby = starPos(j);
        }
        camera.flyTo(starPos(i), approachDistance(catalog, i), landmarks, radius, flyby ? &*flyby : nullptr);
    };
    // C or a double-click on a nebula: travel to it along Earth's line of sight (its image is
    // right only along that line), stopping where it fills most of the view, and hold the view on
    // that line: scrolling (or W / S) moves closer or farther, from a quarter of that distance out
    // to Earth; Esc frees the camera. Always the reticle approach (a route would leave the line).
    // A galaxy is out of reach (beyond the zoom limit): the scope is pointed at it instead.
    View lastView{};
    std::vector<std::pair<ScreenRect, int>> nebulaNames;  // last frame's nebula names on screen (clickable)
    auto goToNebula = [&](int k) {
        const data::Nebula& n = nebulae.all()[size_t(k)];
        const double aspect = lastView.height > 0 ? double(lastView.width) / double(lastView.height) : 16.0 / 9.0;
        const double half = std::max(length(n.halfUp), length(n.halfRight) / aspect);
        if (n.galaxy) {  // far beyond travel: the scope, framing the card's window (3/4 of it)
            const DVec3 to = n.center - camera.eye();
            follow = kNoStar;
            camera.scopeAt(normalize(to), 2.0 * std::atan(0.8 * half / length(to)));
            return;
        }
        const double fit = half / std::tan(0.5 * OrbitCamera::kNormalFov);
        follow = kNoStar;
        approachStart = length(n.center - camera.eye());
        lastApproach = kNoStar;
        regionName = n.name;
        regionDetail = n.kind;
        camera.approachOnAxis(n.center, fit, n.normal, 0.25 * fit, std::max(fit, 0.999 * length(n.center)));
    };
    auto selectStar = [&](uint32_t i) {
        selected = i;
        selectedNebula = -1;
    };
    auto selectNebula = [&](int k) {
        selected = kNoStar;
        selectedNebula = k;
    };
    auto detailsInput = [&](const View& v) {
        StarDetailsInput d;
        d.index = selected;
        d.record = &catalog.stars[selected];
        d.physics = selected < catalog.physics.size() ? &catalog.physics[selected] : nullptr;
        d.info = selected < starInfo.size() ? &starInfo[selected] : nullptr;
        d.simbad = extras.simbad(selected);
        d.eye = v.eye;
        return d;
    };
    auto bodyInput = [&](const View& v) { return BodyDetailsInput{selected, &bodies, v.eye}; };
    auto detailsRegion = [&](const View& v) {
        if (blackHoles.isHole(selected))
            return holeDetails.region(text, v, blackHoles.hole(blackHoles.holeOf(selected)), length(starPos(selected) - v.eye));
        return bodies.isBody(selected) ? bodyDetails.region(text, v, bodyInput(v)) : details.region(text, v, detailsInput(v));
    };
    auto systemInput = [&]() {
        SystemPanelInput d;
        d.index = bodies.isExoplanet(selected) ? uint32_t(bodies.body(selected).host) : selected;  // a planet: its star's system
        if (blackHoles.isHole(selected)) d.index = kNoStar;  // its own panel says it all
        d.catalog = &catalog;
        d.info = &starInfo;
        d.extras = &extras;
        return d;
    };
    float lastGain = 0;
    double clockSeconds = 0;
    double frameDt = 1.0 / 60.0;
    HudState hud;
    window->setHelp("Stellar Cartography — Controls", helpSections());
    if (opt.showHelp) window->showHelp(true);
    std::puts("Press H in the window for controls.");

    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    auto titleTimer = last;
    FrameClock frameClock;
    int framesSinceTitle = 0;

    // Movie recording (R; Shift+R with the panels): frames copied on the GPU into the writer's buffers.
    std::shared_ptr<platform::MovieWriter> movie;
    std::string movieName;
    Clock::time_point movieStart;
    double movieLastFrame = -1.0;         // seconds into the movie of the last frame taken
    rhi::Texture* movieTarget = nullptr;  // set while drawing a frame the movie takes
    bool movieOverlays = false;           // Shift+R: the movie takes the panels and status too
    std::string notice;                   // a brief note on screen: a file saved, or why not
    Clock::time_point noticeUntil;
    auto showNotice = [&](std::string s, bool print = true) {
        if (print) std::printf("%s\n", s.c_str());
        notice = std::move(s);
        noticeUntil = Clock::now() + std::chrono::seconds(4);
    };
    auto stopMovie = [&] {
        if (!movie) return;
        device->waitIdle();  // the frames in flight reach the writer
        std::string err;
        const bool ok = movie->finish(err);
        const uint64_t frames = movie->framesWritten();
        movie.reset();
        swapchain->setCopyable(false);
        platform::playSound(platform::Sound::RecordStop);
        if (ok) showNotice("Saved " + movieName + " (" + std::to_string(frames) + " frames)");
        else showNotice("The movie was not saved: " + err);
    };
    auto startMovie = [&](bool overlays) {
        movieName = "Stellar Cartography " + platform::timestampForFileName() + ".mov";
        std::string err;
        auto w = platform::MovieWriter::create(platform::userFolder(platform::UserFolder::Movies) + "/" + movieName,
                                               swapchain->width(), swapchain->height(), err);
        if (!w) {
            showNotice("Cannot record: " + err);
            return;
        }
        movie = std::move(w);
        movieStart = Clock::now();
        movieLastFrame = -1.0;
        movieOverlays = overlays;
        swapchain->setCopyable(true);
        platform::playSound(platform::Sound::RecordStart);
    };

    for (int frame = 0; !window->shouldClose(); ++frame) {
        platform::FrameScope frameScope;
        window->pollEvents();

        auto now = Clock::now();
        double rawDt = std::chrono::duration<double>(now - last).count();
        last = now;
        double dt = frameClock.tick(std::chrono::duration<double>(now.time_since_epoch()).count(),
                                    window->refreshInterval(), opt.vsync);
        static const bool frameLog = std::getenv("SC_FRAME_LOG") != nullptr;
        if (frameLog) std::fprintf(stderr, "frame %d raw_ms %.3f dt_ms %.3f flying %d dist %.4g phase %d t %.3f gain %.3f gpu_ms %.3f\n", frame, rawDt * 1000, dt * 1000, camera.flying(), camera.current.distance, camera.flightPhase(), camera.flightClock(), autoGain(camera.exposureDistance(), true), device->lastGpuMilliseconds());
        if (frameLog && renderer.starTree()) {
            const auto& t = renderer.starTree()->stats();
            std::fprintf(stderr, "tree %d opened %u points %llu stars %llu glow %llu blobs %u grids %u cells %llu waiting %u\n", frame,
                         t.opened, (unsigned long long)t.points, (unsigned long long)t.starPoints, (unsigned long long)t.glowPoints,
                         t.splats, t.grids, (unsigned long long)t.cells, t.waiting);
        }

        // ---- input -------------------------------------------------------------------
        // Scripted runs (--frames) ignore real input, so a stray scroll or click can't disturb them.
        platform::InputState simulated;
        if (frame == 3 && opt.clickX >= 0) {
            simulated.clicked = true;
            simulated.clickX = opt.clickX;
            simulated.clickY = opt.clickY;
            simulated.doubleClicked = opt.doubleClick;
        }
        if ((opt.dragX != 0 || opt.dragY != 0) && frame >= 10 && frame < 40) {
            simulated.leftDown = true;
            simulated.shift = opt.dragShift;
            simulated.dragSincePress = 100;
            simulated.mouseDX = opt.dragX;
            simulated.mouseDY = opt.dragY;
        }
        for (const auto& [kf, key] : opt.keys)
            if (kf == frame) simulated.pressed[static_cast<unsigned char>(key)] = true;
        const auto& in = opt.frames > 0 ? simulated : window->input();
        // Left-button motion only counts as a drag past a few points: clicks and double-clicks on a
        // trackpad wobble slightly, and must not nudge the camera.
        bool leftDrag = in.leftDown && in.dragSincePress > kClickSlop;
        bool panDrag = in.rightDown || (leftDrag && in.shift);
        if (in.pressed['o']) camera.scopeUp(!camera.scopeOn());
        if (camera.scopeOn()) {
            // The scope: the eye stays put. Dragging moves the sky with the pointer, scrolling
            // magnifies; moving keys do nothing until it is down.
            const double perPoint = camera.kNormalFov / std::max(1.0, double(lastView.height) / std::max(1.0f, lastView.pixelScale));
            if (leftDrag || panDrag) camera.scopeLook(in.mouseDX * perPoint, -in.mouseDY * perPoint);
            if (in.scrollY != 0) camera.scopeMagnify(std::exp(in.scrollY * 0.01));
            if (in.pinch != 0) camera.scopeMagnify(std::exp(in.pinch * 2.0));
            if (in.down[Key::Left]) camera.scopeLook(0.6 * dt, 0);  // look left
            if (in.down[Key::Right]) camera.scopeLook(-0.6 * dt, 0);
            if (in.down[Key::Up]) camera.scopeLook(0, -0.4 * dt);   // look up
            if (in.down[Key::Down]) camera.scopeLook(0, 0.4 * dt);
        } else {
            if (panDrag) camera.pan(-in.mouseDX * 0.0015, in.mouseDY * 0.0015);
            else if (leftDrag) camera.orbit(-in.mouseDX * 0.005, in.mouseDY * 0.005);
            if (in.scrollY != 0) camera.zoom(std::exp(-in.scrollY * 0.01));
            if (in.pinch != 0) camera.zoom(std::exp(-in.pinch * 2.0));
            if (camera.held()) {  // held on a nebula's line of sight: W / S move along it
                if (in.down['w']) camera.zoom(std::exp(-1.0 * dt));
                if (in.down['s']) camera.zoom(std::exp(1.0 * dt));
            } else {
                if (in.down['w']) camera.moveForward(1.0 * dt);
                if (in.down['s']) camera.moveForward(-1.0 * dt);
            }
            if (in.down['a']) camera.pan(-0.8 * dt, 0);
            if (in.down['d']) camera.pan(0.8 * dt, 0);
            if (in.down['q']) camera.pan(0, -0.8 * dt);
            if (in.down['e']) camera.pan(0, 0.8 * dt);
            if (in.down[Key::Left]) camera.orbit(1.2 * dt, 0);
            if (in.down[Key::Right]) camera.orbit(-1.2 * dt, 0);
            if (in.down[Key::Up]) camera.orbit(0, 0.8 * dt);
            if (in.down[Key::Down]) camera.orbit(0, -0.8 * dt);
        }
        for (char c : {'1', '2', '3', '4'})
            if (in.pressed[c]) camera.jumpTo(presetView(c)), follow = kNoStar;
        auto& s = renderer.settings;
        if (in.pressed['[']) s.exposure /= 1.5f;
        if (in.pressed[']']) s.exposure *= 1.5f;
        if (in.pressed['-']) s.saturation = std::max(0.0f, s.saturation - 0.2f);
        if (in.pressed['=']) s.saturation += 0.2f;
        if (in.pressed['x']) autoGainOn = !autoGainOn;
        if (in.pressed['r']) {
            if (movie) stopMovie();
            else startMovie(in.shift);
        }
        if (in.pressed['k'] && renderer.fieldStarCount() > 0) {  // Gaia's points: on -> tinted -> off
            auto& st = renderer.settings;
            if (!st.fieldStars) st.fieldStars = true, st.fieldTint = false;
            else if (!st.fieldTint) st.fieldTint = true;
            else st.fieldStars = false;
        }
        if (in.pressed['g']) grid.enabled = !grid.enabled;
        if (in.pressed['b']) s.bloom = !s.bloom;
        if (in.pressed['m']) {  // Milky Way: photograph -> eye -> off -> photograph
            if (!s.skyDome) s.skyDome = true, s.skyPhoto = true;
            else if (s.skyPhoto) s.skyPhoto = false;
            else s.skyDome = false;
        }
        if (in.pressed['n']) s.nebulae = !s.nebulae;
        if (in.pressed['v']) grid.dropLines = !grid.dropLines;
        if (in.pressed['i']) hud.showStatus = !hud.showStatus;
        if (in.pressed['l'])
            labelLayer.mode = labelLayer.mode == LabelMode::Names ? LabelMode::All
                              : labelLayer.mode == LabelMode::All ? LabelMode::Off
                                                                  : LabelMode::Names;
        if (in.pressed['f']) window->toggleFullscreen();
        if (in.pressed['t']) reticleTravel = !reticleTravel;
        if (in.pressed['h']) window->showHelp(!window->helpShown());
        // Selection: click picks a star (or clears), double-click or C flies to it.
        if (in.clicked && lastView.width > 0) {
            float px = in.clickX * lastView.pixelScale, py = in.clickY * lastView.pixelScale;
            bool onPanel = false;
            if (selected != kNoStar) {
                for (ScreenRect r : {detailsRegion(lastView),
                                     systemPanel.region(text, lastView, systemInput())})
                    onPanel |= px >= r.x0 && px <= r.x1 && py >= r.y0 && py <= r.y1;
            }
            if (selectedNebula >= 0) {
                ScreenRect r = nebulaDetails.region(text, lastView, nebulae.all()[size_t(selectedNebula)]);
                onPanel |= px >= r.x0 && px <= r.x1 && py >= r.y0 && py <= r.y1;
            }
            if (!onPanel) {
                uint32_t hit = kNoStar;
                double hitDist = INFINITY;
                for (const auto& e : planets.entries()) {  // a planet's disk first, nearest wins
                    ScreenPoint p = projectToScreen(lastView, lastView.eye + e.rel);
                    float r = std::max(e.diskPixels, 6.0f * lastView.pixelScale);
                    if (p.visible && std::hypot(p.x - px, p.y - py) <= r && e.distancePc < hitDist)
                        hit = e.record, hitDist = e.distancePc;
                }
                int nebulaHit = -1;
                const float slop = 4.0f * lastView.pixelScale;
                for (const auto& [r, k] : nebulaNames)  // a nebula's name
                    if (px >= r.x0 - slop && px <= r.x1 + slop && py >= r.y0 - slop && py <= r.y1 + slop) nebulaHit = k;
                if (hit == kNoStar && nebulaHit < 0) hit = pickStar(lastView, catalog, renderer.settings, lastGain, resolved, px, py, starPos);
                bool nearStar = false;  // the click is right on the picked star
                if (hit != kNoStar) {
                    const ScreenPoint sp = projectToScreen(lastView, starPos(hit), 1.0f);
                    nearStar = sp.visible && std::hypot(sp.x - px, sp.y - py) <= std::max(resolved.diskPixels(hit), 0.0f) + 8.0f * lastView.pixelScale;
                }
                // Else a nebula's image under the pointer (within its bright part), the most central
                // first, unless the click is right on a star.
                if (nebulaHit < 0 && !nearStar && renderer.settings.nebulae) {
                    const double th = std::tan(0.5 * double(lastView.fovY));
                    const double nx = (2.0 * px / lastView.width - 1.0) * th * lastView.width / lastView.height;
                    const double ny = (1.0 - 2.0 * py / lastView.height) * th;
                    const DVec3 ray = normalize(lastView.forward + lastView.right * nx + lastView.up * ny);
                    double best = 0.75;
                    for (size_t k = 0; k < nebulae.all().size(); ++k) {
                        const data::Nebula& n = nebulae.all()[k];
                        double u, v;
                        if (StarRenderer::nebulaFade(n, lastView.eye) < 0.3f || !n.cardUv(lastView.eye, ray, u, v)) continue;
                        if (const double r = data::Nebula::windowRadius(u, v); r < best) best = r, nebulaHit = int(k);
                    }
                }
                if (nebulaHit >= 0) {
                    selectNebula(nebulaHit);
                    if (in.doubleClicked) goToNebula(nebulaHit);
                } else {
                    if (hit != kNoStar || !in.doubleClicked) selectStar(hit);
                    if (hit != kNoStar && in.doubleClicked) flyToStar(hit);
                }
            }
        }
        if (frame == 3 && !opt.flyTo.empty()) {
            uint32_t i = findStar(starInfo, opt.flyTo);
            if (i != kNoStar) {
                selectStar(i);
                flyToStar(i);
            } else if (int k = findNebula(nebulae, opt.flyTo); k >= 0) {
                selectNebula(k);
                goToNebula(k);
            }
        }
        if (frame == 6 && opt.magnify > 0 && camera.scopeOn())
            camera.scopeMagnify(camera.fovGoal * opt.magnify / OrbitCamera::kNormalFov);
        if (in.pressed['c'] && selected != kNoStar) flyToStar(selected);
        if (in.pressed['c'] && selectedNebula >= 0) goToNebula(selectedNebula);

        // Star browser (/): search as you type; pick to select, Return / double-click to fly.
        if (in.pressed['/']) window->showBrowser(true);
        if (in.browserQueryChanged) showBrowserResults(in.browserQuery);
        if (in.browserSelected >= 0 && size_t(in.browserSelected) < browserResults.size()) {
            const BrowserRow& r = browserResults[size_t(in.browserSelected)];
            r.nebula >= 0 ? selectNebula(r.nebula) : selectStar(r.star);
        }
        if (in.browserActivated >= 0 && size_t(in.browserActivated) < browserResults.size()) {
            const BrowserRow& r = browserResults[size_t(in.browserActivated)];
            if (r.nebula >= 0) {
                selectNebula(r.nebula);
                goToNebula(r.nebula);
            } else {
                selectStar(r.star);
                flyToStar(selected);
            }
        }
        if (in.pressed[Key::Escape]) {  // Esc: scope down, then free a held view, clear the selection, leave full screen, quit
            if (camera.scopeOn()) camera.scopeUp(false);
            else if (camera.held()) camera.release();
            else if (selected != kNoStar || selectedNebula >= 0) selectStar(kNoStar);
            else if (window->isFullscreen()) window->toggleFullscreen();
            else break;
        }

        // Don't fly into a star: if the orbit target lies inside a resolved star, keep the eye
        // outside its surface.
        for (const auto& e : resolved.entries()) {
            const auto& s = catalog.stars[e.index];
            double off = length(camera.goal.target - DVec3(double(s.x), double(s.y), double(s.z)));
            if (off < e.radiusPc) camera.goal.distance = std::max(camera.goal.distance, off + 1.05 * e.radiusPc);
        }
        // Bodies keep out of the camera too.
        for (size_t k = 0; k < bodies.count(); ++k) {
            const uint32_t rec = bodies.recordOf(int(k));
            const double off = length(camera.goal.target - starPos(rec)), r = bodies.radiusPc(rec);
            if (off < r) camera.goal.distance = std::max(camera.goal.distance, off + 1.05 * r);
        }
        camera.update(dt);
        clockSeconds += dt;
        // Held on a nebula: expose for it, as its photograph was, so its brightest part comes out
        // near white (everything else brightens alike). Eases in log, back to 1 once released.
        {
            float goal = 1.0f;
            bool onNebula = false;
            if (camera.held() && renderer.settings.nebulae)
                for (const data::Nebula& n : nebulae.all())
                    if (length(n.center - camera.current.target) < 1e-9) {
                        onNebula = true;
                        const float peak = renderer.nebulaPeakLight(n) * renderer.settings.displayExposure;
                        if (peak > 0) goal = std::clamp(kNebulaWhite / peak, 1.0f, n.maxBoost > 0 ? n.maxBoost : 1000.0f);
                    }
            const float ease = float(1.0 - std::exp(-2.0 * dt));
            float& b = renderer.settings.exposureBoost;
            b = std::exp(std::lerp(std::log(b), std::log(goal), ease));
            // Auto-gain rests while held on a nebula: the nebula's exposure stands in for it.
            autoGainWeight = std::lerp(autoGainWeight, onNebula ? 0.0f : 1.0f, ease);
        }
        // Place the Solar System on the date; the camera rides along with the body it went to.
        if (!bodies.empty() || !blackHoles.empty()) {
            const DVec3 before = follow != kNoStar ? starPos(follow) : DVec3{};
            const double jd = data::kJ2000Jd + startDays + clockSeconds / 86400.0;
            if (!bodies.empty()) bodies.update(jd, camera.eye(), catalog);
            blackHoles.update(jd, catalog);
            if (follow != kNoStar) camera.translate(starPos(follow) - before);
        }
        frameDt = dt;

        // ---- render ------------------------------------------------------------------
        uint32_t w = window->pixelWidth(), h = window->pixelHeight();
        if (w == 0 || h == 0) continue;
        if (w != swapchain->width() || h != swapchain->height()) {
            if (movie) stopMovie();  // a movie keeps one size
            swapchain->resize(w, h);
        }

        View view = camera.makeView(w, h, window->contentScale());
        if (frame == 0) renderer.warmUpStarTree(view);  // the first frame shows the stars, not their blobs
        float gain = autoGain(camera.exposureDistance(), autoGainOn) * autoGainWeight;
        resolved.movingFirst = blackHoles.empty() ? UINT32_MAX : blackHoles.first();
        resolved.movingPosition = starPos;
        resolved.update(view, catalog, renderer.settings.saturation,
                        StarLightModel{renderer.settings.magReference + gain, renderer.settings.exposure,
                                       renderer.settings.pointSizeMin * view.pixelScale},
                        clockSeconds, startDays + clockSeconds / 86400.0);
        planets.prepare(view, bodies, catalog);  // fades the bodies' points as their disks come in
        renderer.updateMoving(catalog, view.eye, starPos);
        // The black hole that bends the view most (one at a time): the lens pass.
        renderer.setLensTarget(nullptr);
        if (!blackHoles.empty()) {
            double best = 0;
            for (size_t k = 0; k < blackHoles.all().size(); ++k) {
                LensTarget t = lensTargetFor(blackHoles.hole(int(k)), blackHoles.holePc(int(k)));
                if (!BlackHoleLens::visible(t, view, renderer.lensSettings().minPixels)) continue;
                const double d = length(t.position - view.eye);
                const double size = std::max(std::sqrt(2.0 * t.rsPc / d), t.discKind != SC_LENS_DISC_NONE ? t.discOuterRs * t.rsPc / d : 0.0);
                if (size > best) best = size, lensTarget = t;
            }
            if (best > 0) renderer.setLensTarget(&lensTarget);
        }
        lastView = view;
        lastGain = gain;
        if (frameLog && selected != kNoStar) {
            ScreenPoint sp = projectToScreen(view, starPos(selected), 1.0f);
            float keep = 1.0f;
            const auto& sup = resolved.suppress();
            for (uint32_t k = 0; k < sup.count; ++k)
                if (sup.index[k] == selected) keep = sup.keep[k];
            std::fprintf(stderr, "sel %d x %.3f y %.3f disk %.3f keep %.3f dist %.4g\n", frame, sp.x, sp.y,
                         resolved.diskPixels(selected), keep, length(starPos(selected) - view.eye));
        }

        DrawFn draw = [&](rhi::CommandList& c, rhi::Texture* target) {
            renderer.render(c, view, target, gain, &resolved, float(clockSeconds));
            text.begin(view.width, view.height);
            hud.labels = labelLayer.mode;
            hud.grid = grid.enabled;
            hud.dropLines = grid.dropLines;
            hud.autoGain = autoGainOn;
            hud.bloom = renderer.settings.bloom;
            hud.gaia = renderer.fieldStarCount() == 0 ? -1 : !renderer.settings.fieldStars ? 0 : renderer.settings.fieldTint ? 2 : 1;
            hud.skyDome = !renderer.hasSkyDome() ? -1 : !renderer.settings.skyDome ? 0 : renderer.settings.skyPhoto ? 2 : 1;
            hud.nebulae = renderer.hasNebulae() ? int(renderer.settings.nebulae) : -1;
            hud.exposure = renderer.settings.exposure;
            hud.exposureBoost = renderer.settings.exposureBoost;
            hud.saturation = renderer.settings.saturation;
            {
                // The catalogue, Gaia's G < 12 layer and the star tree's stars (none counted twice:
                // each holds the stars the ones before it lack).
                uint64_t shown = renderer.starCount() + (renderer.settings.fieldStars ? renderer.fieldStarCount() : 0);
                hud.starsDrawn = 0;
                if (renderer.hasStarTree() && renderer.settings.starTree) {
                    hud.starsDrawn = shown + renderer.starTree()->stats().points;
                    shown += starTree.pointCount();
                }
                hud.starCount = shown;
            }
            hud.zoomDistancePc = camera.current.distance;
            hud.target = camera.current.target;
            hud.speedPcPerSec = camera.speed();
            hud.reticleTravel = reticleTravel;
            hud.recordingOverlays = movieOverlays;
            hud.recordingSeconds = movie ? std::chrono::duration<double>(now - movieStart).count() : -1.0;
            hud.notice = notice;
            hud.noticeOpacity = float(std::clamp(std::chrono::duration<double>(noticeUntil - now).count() / 0.5, 0.0, 1.0));
            hud.refreshHz = opt.vsync && window->refreshInterval() > 0 ? float(1.0 / window->refreshInterval()) : 0.0f;
            labelLayer.blocked = hudRegions(text, view, hud);
            if (selectedNebula >= 0) labelLayer.blocked.push_back(nebulaDetails.region(text, view, nebulae.all()[size_t(selectedNebula)]));
            if (camera.scopeOn())
                labelLayer.blocked.push_back(drawScope(nullptr, text, view, camera.magnification(), nebulae, renderer.settings.nebulae));
            // Held on a nebula's line of sight: which, and how to get out.
            const data::Nebula* heldOn = nullptr;
            if (camera.held())
                for (const data::Nebula& n : nebulae.all())
                    if (length(n.center - camera.current.target) < 1e-9) heldOn = &n;
            if (heldOn) labelLayer.blocked.push_back(drawHeld(nullptr, text, view, *heldOn));
            if (selected != kNoStar) {
                labelLayer.blocked.push_back(detailsRegion(view));
                if (ScreenRect r = systemPanel.region(text, view, systemInput()); r.x1 > r.x0)
                    labelLayer.blocked.push_back(r);
            }
            for (const auto& e : resolved.entries()) {  // keep labels off resolved disks
                ScreenPoint p = projectToScreen(view, view.eye + e.rel, 1.0f);
                float r = e.diskPixels * 0.92f;
                if (e.diskPixels > 4.0f * view.pixelScale) labelLayer.blocked.push_back({p.x - r, p.y - r, p.x + r, p.y + r});
            }
            for (const auto& e : planets.entries()) {  // and off planets
                ScreenPoint p = projectToScreen(view, view.eye + e.rel, 1.0f);
                float r = e.diskPixels * 0.92f;
                if (e.diskPixels > 4.0f * view.pixelScale) labelLayer.blocked.push_back({p.x - r, p.y - r, p.x + r, p.y + r});
            }
            auto labelCompanions = [&](const std::vector<uint32_t>& members, uint32_t hostIndex) {
                const std::string host =
                    starDisplayName(hostIndex < starInfo.size() ? &starInfo[hostIndex] : nullptr, hostIndex);
                const ScreenPoint hp = projectToScreen(view, starPos(hostIndex));
                const float lineH = text.font().ascent - text.font().descent;
                std::vector<ScreenRect> drawn;
                for (uint32_t j : members) {
                    ScreenPoint p = projectToScreen(view, starPos(j));
                    if (!p.visible) continue;
                    // Fade in as the companion separates from its host on screen (until then the
                    // two read as one point, and the host's own label covers it).
                    float sep = std::hypot(p.x - hp.x, p.y - hp.y);
                    float fade = hp.visible ? std::clamp((sep - 1.5f * lineH) / lineH, 0.0f, 1.0f) : 1.0f;
                    if (fade <= 0) continue;
                    std::string label = starDisplayName(j < starInfo.size() ? &starInfo[j] : nullptr, j) +
                                        "  ·  companion of " + host;
                    float off = std::max(resolved.diskPixels(j), 6.0f * view.pixelScale) + 6.0f * view.pixelScale;
                    float x = p.x + off, baseline = p.y + text.font().ascent * 0.35f;
                    ScreenRect r{x, baseline - text.font().ascent, x + text.measure(label), baseline + text.font().descent};
                    if (std::any_of(drawn.begin(), drawn.end(), [&](const ScreenRect& d) { return d.overlaps(r); })) continue;
                    drawn.push_back(r);
                    labelLayer.blocked.push_back(r);  // star labels keep clear of it
                    text.addText(label, x, baseline, Rgba8{255, 205, 150, uint8_t(230 * fade)});
                }
            };
            if (selected != kNoStar) {
                // Label the selected star's companions, so e.g. Sirius B reads as a real object
                // when the camera passes it (it is otherwise as bright as Sirius at close range).
                if (companionsFor != selected) {
                    companions = bodies.isBody(selected) ? std::vector<uint32_t>{} : companionsOf(catalog, selected);
                    if (blackHoles.owns(selected)) {  // a black hole and its star
                        companions.clear();
                        const uint32_t hr = blackHoles.recordOf(blackHoles.holeOf(selected));
                        for (uint32_t j = hr; j < blackHoles.first() + blackHoles.count() && blackHoles.holeOf(j) == blackHoles.holeOf(selected); ++j)
                            if (j != selected) companions.push_back(j);
                    }
                    companionsFor = selected;
                }
                labelCompanions(companions, selected);
            }
            // The reticle (reticle travel): its box and readout keep star labels away.
            const auto ret = camera.reticle();
            ReticleInput reticleIn;
            if (ret.opacity > 0) {
                // The reticle's star: the destination (the selection may have moved on).
                uint32_t dest = kNoStar;
                for (uint32_t k : {selected, lastApproach})
                    if (k != kNoStar && length(starPos(k) - ret.star) < 1e-9) dest = k;
                reticleIn.state = ret;
                reticleIn.name = dest != kNoStar ? starDisplayName(dest < starInfo.size() ? &starInfo[dest] : nullptr, dest) : "";
                for (const data::Nebula& n : nebulae.all())
                    if (dest == kNoStar && length(n.center - ret.star) < 1e-9) reticleIn.name = n.name;
                reticleIn.regionName = regionName;
                reticleIn.regionDetail = regionDetail;
                reticleIn.distancePc = length(ret.star - view.eye);
                reticleIn.startDistancePc = approachStart;
                reticleIn.diskPixels = dest != kNoStar ? std::max(resolved.diskPixels(dest), planets.diskPixels(dest)) : 0.0f;
                if (ScreenRect r = drawReticle(nullptr, text, view, reticleIn); r.x1 > r.x0) labelLayer.blocked.push_back(r);
            }
            labelLayer.resolved = &resolved;
            labelLayer.planets = &planets;
            labelLayer.bodies = &bodies;
            labelLayer.movingFirst = blackHoles.empty() ? UINT32_MAX : blackHoles.first();
            labelLayer.movingPosition = starPos;
            labelLayer.frameSeconds = frameDt;
            labelLayer.layout(view, renderer.settings, gain, text);
            nebulaNames.clear();
            if (labelLayer.mode != LabelMode::Off && renderer.settings.nebulae)
                nebulaNames = drawNebulaLabels(text, view, nebulae, labelLayer.blocked);
            lines.begin(view);
            // Grid scale (picks which distance rings show, and how far out drop lines reach): the
            // zoom distance, or the distance from the Sun (where the rings are centred) if larger,
            // and never below 3 pc. Close to a star, after a fly-to or in the Sun close-up (4),
            // the zoom is a few stellar radii; without these, no ring would qualify and the grid
            // and drop lines would vanish. The zoom is the camera's exposure distance: during a
            // flight the orbit distance jumps at once to the distance to the destination (hundreds
            // of parsecs for a far nebula or star), which would switch the grid to rings that size
            // before the camera has moved; the exposure distance holds the zoom at the start and
            // blends to the arrival.
            constexpr double kMinGridScalePc = 3.0;
            const double gridScale = std::max({camera.exposureDistance(), length(view.eye), kMinGridScalePc});
            // Drop lines for labelled stars, except stars drawn as a disk (lines have no depth, so
            // the line would be drawn across the star instead of hidden behind or below it).
            std::vector<uint32_t> dropStars;
            std::vector<float> dropOpacity;
            for (size_t k = 0; k < labelLayer.placedStars().size(); ++k) {
                uint32_t j = labelLayer.placedStars()[k];
                if (std::max(resolved.diskPixels(j), planets.diskPixels(j)) > 4.0f * view.pixelScale) continue;
                dropStars.push_back(j);
                dropOpacity.push_back(labelLayer.placedOpacity()[k]);
            }
            grid.draw(view, gridScale, catalog, dropStars, dropOpacity, lines, text);
            lines.flush(c, target);
            ribbon.draw(c, target, view, camera.route(), float(clockSeconds));
            if (ret.opacity > 0) drawReticle(&text, text, view, reticleIn);
            // Text so far is the sky's (names, credits, grid, reticle): a movie keeps it. What
            // follows (selection brackets, panels, scope, status) is the interface: it does not.
            const size_t interfaceText = text.mark();
            if (selected != kNoStar) {
                if (ret.opacity <= 0 || length(starPos(selected) - ret.star) > 1e-9)  // the reticle replaces it
                    drawSelectionMarker(text, view, starPos(selected),
                                    std::max({resolved.diskPixels(selected), planets.diskPixels(selected), 3.0f * view.pixelScale}));
                if (blackHoles.isHole(selected))
                    holeDetails.draw(text, view, blackHoles.hole(blackHoles.holeOf(selected)), length(starPos(selected) - view.eye));
                else if (bodies.isBody(selected)) bodyDetails.draw(text, view, bodyInput(view));
                else details.draw(text, view, detailsInput(view));
                systemPanel.draw(text, view, systemInput());
            }
            if (selectedNebula >= 0) {
                const data::Nebula& n = nebulae.all()[size_t(selectedNebula)];
                // Brackets round its bright part, unless it fills the view (the panel says what it is).
                const double d = length(n.center - view.eye);
                const float halfPx = float(length(n.halfUp) / d / std::tan(0.5 * view.fovY) * 0.5 * view.height);
                if (halfPx * 0.75f < 0.4f * float(view.height)) drawSelectionMarker(text, view, n.center, halfPx * 0.75f);
                nebulaDetails.draw(text, view, n);
            }
            if (camera.scopeOn()) drawScope(&text, text, view, camera.magnification(), nebulae, renderer.settings.nebulae);
            if (heldOn) drawHeld(&text, text, view, *heldOn);
            drawHud(text, view, hud);
            const size_t recordingText = text.mark();  // REC and its note: never in a movie
            drawRecordingIndicator(text, view, hud);
            // The movie takes the frame at the cut: after the sky's text (R), or after the panels too (Shift+R).
            const size_t cut = movieOverlays ? recordingText : interfaceText;
            text.flush(c, target, 0, cut);
            if (movieTarget) c.copyTexture(target, movieTarget);
            text.flush(c, target, cut);
        };

        auto cmd = device->beginCommandList();
        if (rhi::Texture* backbuffer = swapchain->acquireNextImage()) {
            platform::MovieWriter::Frame movieFrame;
            std::shared_ptr<rhi::Texture> movieTexture;
            // At most 60 frames a second (a faster display's extra frames are skipped), and none
            // while the encoder is behind.
            const double movieSeconds = movie ? std::chrono::duration<double>(now - movieStart).count() : 0.0;
            constexpr double kMovieFrame = 1.0 / 60.0, kSlack = 0.002;
            if (movie && (movieLastFrame < 0 || movieSeconds - movieLastFrame >= kMovieFrame - kSlack) &&
                (movieFrame = movie->beginFrame())) {
                movieTexture = device->createTextureFromSurface(movieFrame.surface, movie->width(), movie->height(),
                                                                outputFormat);
                movieLastFrame = movieSeconds;
            }
            movieTarget = movieTexture.get();
            draw(*cmd, backbuffer);
            movieTarget = nullptr;
            if (movieTexture)
                cmd->onCompleted([m = movie, movieFrame, movieTexture, t = movieSeconds] { m->endFrame(movieFrame, t); });
            cmd->present(swapchain.get());
        }
        cmd->commit();

        bool lastFrame = opt.frames > 0 && frame + 1 >= opt.frames;
        if (in.pressed['p'] || (lastFrame && !opt.screenshotPath.empty())) {
            std::string path = opt.screenshotPath;
            if (path.empty()) {
                const std::string dir = platform::userFolder(platform::UserFolder::Pictures) + "/";
                const std::string stem = "Stellar Cartography " + platform::timestampForFileName();
                path = dir + stem + ".png";
                for (int k = 2; std::filesystem::exists(path); ++k) path = dir + stem + " " + std::to_string(k) + ".png";
            }
            if (in.pressed['p']) platform::playSound(platform::Sound::Shutter);  // not for scripted --screenshot runs
            saveScreenshot(*device, draw, view, outputFormat, path);
            if (in.pressed['p']) showNotice("Saved " + std::filesystem::path(path).filename().string(), false);
        }
        if (lastFrame) break;

        // ---- status --------------------------------------------------------------------
        ++framesSinceTitle;
        double elapsed = std::chrono::duration<double>(now - titleTimer).count();
        if (elapsed >= 0.5) {
            hud.fps = float(framesSinceTitle / elapsed);
            titleTimer = now;
            framesSinceTitle = 0;
        }
    }
    stopMovie();
    device->waitIdle();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(parseArgs(argc, argv));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
