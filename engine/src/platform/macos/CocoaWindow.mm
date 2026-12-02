// macOS window: NSWindow + layer-backed NSView whose layer is a CAMetalLayer.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "platform/Platform.h"

#include <cmath>

using sc::platform::InputState;
namespace Key = sc::platform::Key;

static int keyFor(NSEvent* e) {
    switch (e.keyCode) {
        case 123: return Key::Left;
        case 124: return Key::Right;
        case 125: return Key::Down;
        case 126: return Key::Up;
        case 53: return Key::Escape;
        default: break;
    }
    NSString* s = e.charactersIgnoringModifiers.lowercaseString;
    if (s.length == 0) return -1;
    unichar c = [s characterAtIndex:0];
    return c < 128 ? (int)c : -1;
}

@interface SCView : NSView
@property(nonatomic, assign) InputState* input;
@end

@implementation SCView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
    }
    return self;
}
- (CALayer*)makeBackingLayer { return [CAMetalLayer layer]; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }
- (void)mouseDown:(NSEvent*)e {
    _input->leftDown = true;
    _input->dragSincePress = 0;
}
- (void)mouseUp:(NSEvent*)e {
    _input->leftDown = false;
    if (_input->dragSincePress > 4.0f) return;  // that was a drag, not a click (kClickSlop in main)
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    _input->clicked = true;
    _input->doubleClicked = e.clickCount >= 2;
    _input->clickX = (float)p.x;
    _input->clickY = (float)(self.bounds.size.height - p.y);
}
- (void)rightMouseDown:(NSEvent*)e { _input->rightDown = true; }
- (void)rightMouseUp:(NSEvent*)e { _input->rightDown = false; }
- (void)mouseDragged:(NSEvent*)e {
    _input->mouseDX += e.deltaX;
    _input->mouseDY += e.deltaY;
    _input->dragSincePress += (float)std::hypot(e.deltaX, e.deltaY);
}
- (void)rightMouseDragged:(NSEvent*)e { _input->mouseDX += e.deltaX; _input->mouseDY += e.deltaY; }
- (void)scrollWheel:(NSEvent*)e {
    double dy = e.scrollingDeltaY;
    if (!e.hasPreciseScrollingDeltas) dy *= 8.0;  // mouse wheel lines -> roughly trackpad points
    _input->scrollY += (float)dy;
}
- (void)magnifyWithEvent:(NSEvent*)e { _input->pinch += (float)e.magnification; }
- (void)keyDown:(NSEvent*)e {
    int k = keyFor(e);
    if (k < 0) return;
    if (!e.isARepeat) _input->pressed[k] = true;
    _input->down[k] = true;
}
- (void)keyUp:(NSEvent*)e {
    int k = keyFor(e);
    if (k >= 0) _input->down[k] = false;
}
- (void)flagsChanged:(NSEvent*)e { _input->shift = (e.modifierFlags & NSEventModifierFlagShift) != 0; }
@end

@interface SCDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, assign) bool* closeFlag;
@end

@implementation SCDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    *_closeFlag = true;  // let the main loop shut down cleanly
    return NSTerminateCancel;
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    *_closeFlag = true;
    return NO;
}
@end

namespace sc::platform {
namespace {

class CocoaWindow final : public Window {
public:
    explicit CocoaWindow(const WindowDesc& d) {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        delegate_ = [SCDelegate new];
        delegate_.closeFlag = &closeRequested_;
        NSApp.delegate = delegate_;
        buildMenu(d.title);
        [NSApp finishLaunching];

        NSRect rect = NSMakeRect(0, 0, d.width, d.height);
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
        window_ = [[NSWindow alloc] initWithContentRect:rect styleMask:style backing:NSBackingStoreBuffered defer:NO];
        window_.releasedWhenClosed = NO;
        window_.title = [NSString stringWithUTF8String:d.title.c_str()];
        window_.delegate = delegate_;
        window_.backgroundColor = NSColor.blackColor;
        view_ = [[SCView alloc] initWithFrame:rect];
        view_.input = &input_;
        window_.contentView = view_;
        [window_ makeFirstResponder:view_];
        [window_ center];
        [window_ makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        updateScale();
        if (d.fullscreen) toggleFullscreen();
    }

    ~CocoaWindow() override { [window_ close]; }

    void pollEvents() override {
        input_.beginFrame();
        @autoreleasepool {
            while (NSEvent* ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                    untilDate:nil
                                                       inMode:NSDefaultRunLoopMode
                                                      dequeue:YES]) {
                [NSApp sendEvent:ev];
            }
        }
        if (!window_.isKeyWindow) input_.leftDown = input_.rightDown = false;
        updateScale();
    }

    bool shouldClose() const override { return closeRequested_; }
    void* nativeSurface() override { return (__bridge void*)view_.layer; }
    uint32_t pixelWidth() const override { return (uint32_t)(view_.bounds.size.width * contentScale()); }
    uint32_t pixelHeight() const override { return (uint32_t)(view_.bounds.size.height * contentScale()); }
    float contentScale() const override { return (float)window_.backingScaleFactor; }
    void setTitle(const std::string& t) override { window_.title = [NSString stringWithUTF8String:t.c_str()]; }
    void toggleFullscreen() override { [window_ toggleFullScreen:nil]; }
    bool isFullscreen() const override { return (window_.styleMask & NSWindowStyleMaskFullScreen) != 0; }
    double refreshInterval() const override {
        NSScreen* screen = window_.screen ?: NSScreen.mainScreen;
        NSInteger fps = screen.maximumFramesPerSecond;
        return fps > 0 ? 1.0 / double(fps) : 0.0;
    }
    const InputState& input() const override { return input_; }

private:
    void updateScale() { view_.layer.contentsScale = window_.backingScaleFactor; }

    void buildMenu(const std::string& title) {
        NSMenu* bar = [NSMenu new];
        NSMenuItem* appItem = [NSMenuItem new];
        [bar addItem:appItem];
        NSMenu* appMenu = [NSMenu new];
        NSString* quit = [@"Quit " stringByAppendingString:[NSString stringWithUTF8String:title.c_str()]];
        [appMenu addItemWithTitle:quit action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        NSApp.mainMenu = bar;
    }

    NSWindow* window_;
    SCView* view_;
    SCDelegate* delegate_;
    InputState input_;
    bool closeRequested_ = false;
};

}  // namespace

std::unique_ptr<Window> Window::create(const WindowDesc& desc) { return std::make_unique<CocoaWindow>(desc); }

}  // namespace sc::platform
