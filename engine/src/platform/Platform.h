#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "text/FontAtlas.h"

namespace sc::platform {

// Key codes: printable ASCII keys use their lowercase character; specials below.
namespace Key {
constexpr int Escape = 27;
constexpr int Space = 32;
constexpr int Left = 128;
constexpr int Right = 129;
constexpr int Up = 130;
constexpr int Down = 131;
}  // namespace Key

struct InputState {
    float mouseDX = 0, mouseDY = 0;  // drag deltas in points (DY positive = down)
    float scrollY = 0;               // wheel / two-finger scroll
    float pinch = 0;                 // trackpad magnification delta
    bool leftDown = false, rightDown = false, shift = false;
    // Left click (press and release without dragging), position in points from the top-left.
    bool clicked = false, doubleClicked = false;
    float clickX = 0, clickY = 0;
    float dragSincePress = 0;        // points moved while the left button is down
    std::array<bool, 256> down{};     // held
    std::array<bool, 256> pressed{};  // went down this frame

    // Browser window (see Window::showBrowser).
    std::string browserQuery;         // the search text, as typed
    bool browserQueryChanged = false; // edited this frame
    int browserSelected = -1;         // row picked this frame (click / arrow keys)
    int browserActivated = -1;        // row chosen this frame (double-click / Return)

    void beginFrame() {
        mouseDX = mouseDY = scrollY = pinch = 0;
        clicked = doubleClicked = false;
        pressed.fill(false);
        browserQueryChanged = false;
        browserSelected = browserActivated = -1;
    }
};

// A titled list of (keys, action) rows, for the help window.
struct HelpSection {
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;
};

struct WindowDesc {
    uint32_t width = 1600, height = 900;  // in points
    std::string title = "Stellar Cartography";
    bool fullscreen = false;
};

class Window {
public:
    virtual ~Window() = default;
    static std::unique_ptr<Window> create(const WindowDesc& desc);

    virtual void pollEvents() = 0;  // resets per-frame input, then processes OS events
    virtual bool shouldClose() const = 0;
    virtual void* nativeSurface() = 0;  // macOS: CAMetalLayer*
    virtual uint32_t pixelWidth() const = 0;
    virtual uint32_t pixelHeight() const = 0;
    virtual float contentScale() const = 0;  // pixels per point
    virtual void setTitle(const std::string& title) = 0;
    virtual void toggleFullscreen() = 0;
    virtual bool isFullscreen() const = 0;
    // Display refresh interval in seconds for the screen the window is on (0 if unknown).
    virtual double refreshInterval() const = 0;
    virtual const InputState& input() const = 0;

    // A separate help window (movable to another screen; remembers where it was). Keyboard
    // focus stays with the main window. The user may also close it with its close button.
    virtual void setHelp(const std::string& title, const std::vector<HelpSection>& sections) = 0;
    virtual void showHelp(bool show) = 0;
    virtual bool helpShown() const = 0;

    // A separate browser window: a search field above a results table. Typing reports the query
    // (InputState::browserQuery); the app answers with setBrowserResults. Picking and choosing
    // rows are reported in InputState. While it is open and focused it takes the keyboard;
    // choosing a row hands the keyboard back to the main window.
    virtual void setBrowserColumns(const std::string& title, const std::vector<std::string>& columns) = 0;
    virtual void setBrowserResults(const std::vector<std::vector<std::string>>& rows, const std::string& status) = 0;
    virtual void showBrowser(bool show) = 0;  // showing also focuses the search field
    virtual bool browserShown() const = 0;
};

std::string executableDirectory();

// Rasterise the given code points (plus printable ASCII) into a glyph atlas.
// family: font family/PostScript name; empty = the system UI font. Missing glyphs are skipped.
FontAtlas rasterizeFont(const std::string& family, float pixelSize, const std::vector<uint32_t>& codepoints);

// Write 8-bit BGRA pixels as a PNG. Returns false on failure.
bool writePNG(const std::string& path, uint32_t width, uint32_t height, const uint8_t* bgra, size_t bytesPerRow);

// Decode an image file (JPEG, PNG, ...) to 8-bit BGRA, premultiplied alpha, sRGB values as stored.
// Safe to call from any thread. Returns false on failure.
bool loadImage(const std::string& path, uint32_t& width, uint32_t& height, std::vector<uint8_t>& bgra);

// A camera shutter's click (the system's own sound), for a screenshot. Returns at once.
void playShutterSound();

// Scope for OS-managed temporaries (Objective-C autorelease pool on macOS; no-op elsewhere).
class FrameScope {
public:
    FrameScope();
    ~FrameScope();
    FrameScope(const FrameScope&) = delete;
    FrameScope& operator=(const FrameScope&) = delete;

private:
    void* token_;
};

}  // namespace sc::platform
