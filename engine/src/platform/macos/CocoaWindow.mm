// macOS window: NSWindow + layer-backed NSView whose layer is a CAMetalLayer.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "platform/Platform.h"

#include <algorithm>
#include <cstdlib>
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

// Star browser: search field + table, reporting through InputState.
@interface SCBrowser : NSObject <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property(nonatomic, assign) InputState* input;
@property(nonatomic, strong) NSPanel* panel;
@property(nonatomic, strong) NSSearchField* field;
@property(nonatomic, strong) NSTableView* table;
@property(nonatomic, strong) NSTextField* status;
@property(nonatomic, strong) NSArray<NSArray<NSString*>*>* rows;
@end

@implementation SCBrowser
- (NSInteger)numberOfRowsInTableView:(NSTableView*)t {
    return (NSInteger)_rows.count;
}
- (NSView*)tableView:(NSTableView*)t viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
    NSTextField* cell = [t makeViewWithIdentifier:@"cell" owner:self];
    if (!cell) {
        cell = [NSTextField labelWithString:@""];
        cell.identifier = @"cell";
        cell.lineBreakMode = NSLineBreakByTruncatingTail;
    }
    NSInteger c = [t.tableColumns indexOfObject:col];
    NSArray<NSString*>* r = _rows[(NSUInteger)row];
    cell.stringValue = c < (NSInteger)r.count ? r[(NSUInteger)c] : @"";
    cell.alignment = [col.identifier hasPrefix:@"R"] ? NSTextAlignmentRight : NSTextAlignmentLeft;
    return cell;
}
- (void)tableViewSelectionDidChange:(NSNotification*)n {
    if (_table.selectedRow >= 0) _input->browserSelected = (int)_table.selectedRow;
}
- (void)activate:(id)sender {
    NSInteger row = _table.clickedRow >= 0 ? _table.clickedRow : _table.selectedRow;
    if (row >= 0) _input->browserActivated = (int)row;
}
- (void)controlTextDidChange:(NSNotification*)n {
    _input->browserQuery = _field.stringValue.UTF8String ?: "";
    _input->browserQueryChanged = true;
}
// Arrow keys move through the results and Return chooses, without leaving the search field.
- (BOOL)control:(NSControl*)c textView:(NSTextView*)tv doCommandBySelector:(SEL)sel {
    NSInteger n = _table.numberOfRows, row = _table.selectedRow;
    if (sel == @selector(moveDown:) || sel == @selector(moveUp:)) {
        if (n == 0) return YES;
        row = sel == @selector(moveDown:) ? std::min(n - 1, row + 1) : std::max<NSInteger>(0, row - 1);
        [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)row] byExtendingSelection:NO];
        [_table scrollRowToVisible:row];
        return YES;
    }
    if (sel == @selector(insertNewline:)) {
        if (n > 0) _input->browserActivated = (int)(row >= 0 ? row : 0);
        return YES;
    }
    if (sel == @selector(cancelOperation:) && _field.stringValue.length == 0) {
        [_panel orderOut:nil];  // Esc in an empty field closes the browser
        return YES;
    }
    return NO;
}
@end

@interface SCDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, assign) bool* closeFlag;
@property(nonatomic, assign) sc::platform::InputState* input;
@end

@implementation SCDelegate
// Launch is finished (the menu bar is installed, the app can be activated): leave [NSApp run]
// and return to the engine's own loop. The stop takes effect after the next event, so post one.
- (void)applicationDidFinishLaunching:(NSNotification*)n {
    [NSApp stop:nil];
    NSEvent* e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                   timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
    [NSApp postEvent:e atStart:YES];
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    *_closeFlag = true;  // let the main loop shut down cleanly
    return NSTerminateCancel;
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    *_closeFlag = true;
    return NO;
}
// Full screen is only for the F key (toggleFullscreen): once out of it, the window goes back to
// having no full-screen mode, so its green button zooms (fills the screen) instead.
- (void)windowDidExitFullScreen:(NSNotification*)n {
    ((NSWindow*)n.object).collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
}
// Focus left mid-drag: the button-up goes elsewhere, so let go of the buttons here.
- (void)windowDidResignKey:(NSNotification*)n {
    if (_input) _input->leftDown = _input->rightDown = false;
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
        delegate_.input = &input_;
        NSApp.delegate = delegate_;
        buildMenu(d.title);
        // Finish launching through AppKit's own run loop, once: a bare finishLaunching leaves an
        // unbundled app half launched, and its menu bar and activation then come and go.
        if (!NSRunningApplication.currentApplication.finishedLaunching) [NSApp run];

        NSRect rect = NSMakeRect(0, 0, d.width, d.height);
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
        window_ = [[NSWindow alloc] initWithContentRect:rect styleMask:style backing:NSBackingStoreBuffered defer:NO];
        window_.releasedWhenClosed = NO;
        window_.title = [NSString stringWithUTF8String:d.title.c_str()];
        window_.delegate = delegate_;
        // The green button zooms; full screen is a command of its own (toggleFullscreen).
        window_.collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
        window_.backgroundColor = NSColor.blackColor;
        view_ = [[SCView alloc] initWithFrame:rect];
        view_.input = &input_;
        window_.contentView = view_;
        [window_ makeFirstResponder:view_];
        [window_ center];
        [window_ makeKeyAndOrderFront:nil];
        // Come to the front even when launched from another app's terminal: the macOS 14 [NSApp
        // activate] waits for that app to yield, which a terminal never does.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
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
        // A star chosen in the browser: hand the keyboard back to the main window.
        if (input_.browserActivated >= 0) [window_ makeKeyWindow];
        updateScale();
    }

    bool shouldClose() const override { return closeRequested_; }
    void* nativeSurface() override { return (__bridge void*)view_.layer; }
    uint32_t pixelWidth() const override { return (uint32_t)(view_.bounds.size.width * contentScale()); }
    uint32_t pixelHeight() const override { return (uint32_t)(view_.bounds.size.height * contentScale()); }
    float contentScale() const override { return (float)window_.backingScaleFactor; }
    void setTitle(const std::string& t) override { window_.title = [NSString stringWithUTF8String:t.c_str()]; }
    void toggleFullscreen() override {
        if (!isFullscreen()) window_.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;  // allowed for now
        [window_ toggleFullScreen:nil];
    }
    bool isFullscreen() const override { return (window_.styleMask & NSWindowStyleMaskFullScreen) != 0; }
    double refreshInterval() const override {
        NSScreen* screen = window_.screen ?: NSScreen.mainScreen;
        NSInteger fps = screen.maximumFramesPerSecond;
        return fps > 0 ? 1.0 / double(fps) : 0.0;
    }
    const InputState& input() const override { return input_; }

    void setHelp(const std::string& title, const std::vector<HelpSection>& sections) override {
        helpTitle_ = title;
        helpSections_ = sections;
        if (help_) buildHelp();
    }
    void showHelp(bool show) override {
        if (show) {
            if (!help_) buildHelp();
            [help_ orderFront:nil];  // without taking keyboard focus from the main window
        } else if (help_) {
            [help_ orderOut:nil];
        }
    }
    bool helpShown() const override { return help_ && help_.isVisible; }

    void setBrowserColumns(const std::string& title, const std::vector<std::string>& columns) override {
        browserTitle_ = title;
        browserColumns_ = columns;
    }
    void setBrowserResults(const std::vector<std::vector<std::string>>& rows, const std::string& status) override {
        if (!browser_) buildBrowser();
        NSMutableArray* out = [NSMutableArray arrayWithCapacity:rows.size()];
        for (const auto& r : rows) {
            NSMutableArray* cells = [NSMutableArray arrayWithCapacity:r.size()];
            for (const auto& c : r) [cells addObject:[NSString stringWithUTF8String:c.c_str()] ?: @""];
            [out addObject:cells];
        }
        browser_.rows = out;
        [browser_.table reloadData];
        browser_.status.stringValue = [NSString stringWithUTF8String:status.c_str()] ?: @"";
        if (const char* png = std::getenv("SC_BROWSER_PNG")) {  // testing: render the panel's contents
            NSView* v = browser_.panel.contentView;
            [v layoutSubtreeIfNeeded];
            [browser_.table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            [browser_.table layoutSubtreeIfNeeded];
            for (NSInteger r = 0; r < std::min<NSInteger>(browser_.table.numberOfRows, 20); ++r)
                [browser_.table rowViewAtRow:r makeIfNecessary:YES];
            [v displayIfNeeded];
            NSTableView* t = browser_.table;
            NSRect last = [t rectOfColumn:t.numberOfColumns - 1];
            NSTextField* c0 = [t viewAtColumn:0 row:0 makeIfNecessary:YES];
            std::fprintf(stderr, "browser: %ld rows, table %.0f wide (visible %.0f), last column ends at %.0f, row 0 '%s', status '%s', field '%s'\n",
                         (long)t.numberOfRows, t.frame.size.width, t.enclosingScrollView.contentSize.width,
                         NSMaxX(last), c0.stringValue.UTF8String, browser_.status.stringValue.UTF8String,
                         browser_.field.placeholderString.UTF8String);
            NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
            [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:png] atomically:YES];
        }
    }
    void showBrowser(bool show) override {
        if (show) {
            if (!browser_) buildBrowser();
            [browser_.panel makeKeyAndOrderFront:nil];
            [browser_.panel makeFirstResponder:browser_.field];
            [browser_.field selectText:nil];
        } else if (browser_) {
            [browser_.panel orderOut:nil];
        }
    }
    bool browserShown() const override { return browser_ && browser_.panel.isVisible; }

private:
    void buildBrowser() {
        const CGFloat W = 760, H = 460, pad = 12;
        browser_ = [SCBrowser new];
        browser_.input = &input_;
        NSPanel* p = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, W, H)
                                                styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                          NSWindowStyleMaskResizable | NSWindowStyleMaskUtilityWindow
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
        p.releasedWhenClosed = NO;
        p.hidesOnDeactivate = NO;
        p.floatingPanel = NO;
        p.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        p.title = [NSString stringWithUTF8String:browserTitle_.c_str()];
        p.contentMinSize = NSMakeSize(420, 200);
        [p center];
        [p setFrameAutosaveName:@"StellarCartographyBrowser"];
        NSView* content = p.contentView;

        NSSearchField* field = [[NSSearchField alloc] initWithFrame:NSMakeRect(pad, H - pad - 28, W - 2 * pad, 28)];
        field.placeholderString = @"Star name, designation, HIP / HD number or constellation  (* and ? wildcards)";
        field.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
        field.delegate = browser_;
        field.sendsSearchStringImmediately = YES;
        [content addSubview:field];

        NSTextField* status = [NSTextField labelWithString:@""];
        status.frame = NSMakeRect(pad, pad, W - 2 * pad, 18);
        status.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
        status.textColor = NSColor.secondaryLabelColor;
        [content addSubview:status];

        NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(pad, pad + 26, W - 2 * pad, H - 2 * pad - 28 - 34)];
        scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        scroll.hasVerticalScroller = YES;
        NSTableView* table = [[NSTableView alloc] initWithFrame:scroll.bounds];
        table.usesAlternatingRowBackgroundColors = YES;
        table.allowsMultipleSelection = NO;
        table.intercellSpacing = NSMakeSize(10, 2);
        table.columnAutoresizingStyle = NSTableViewLastColumnOnlyAutoresizingStyle;
        for (size_t i = 0; i < browserColumns_.size(); ++i) {
            // Columns whose title starts with '>' are right-aligned (numbers).
            std::string t = browserColumns_[i];
            bool right = !t.empty() && t[0] == '>';
            if (right) t.erase(0, 1);
            NSTableColumn* col = [[NSTableColumn alloc]
                initWithIdentifier:[NSString stringWithFormat:@"%@%zu", right ? @"R" : @"L", i]];
            col.title = [NSString stringWithUTF8String:t.c_str()];
            if (right) col.headerCell.alignment = NSTextAlignmentRight;
            // Widths by position (name, designation, constellation, type, numbers); the panel
            // is resizable and columns can be dragged wider.
            static const CGFloat kWidths[] = {160, 100, 120, 100};
            col.width = right ? (i + 1 == browserColumns_.size() ? 50 : 80) : (i < 4 ? kWidths[i] : 100);
            col.minWidth = 40;
            [table addTableColumn:col];
        }
        table.dataSource = browser_;
        table.delegate = browser_;
        table.target = browser_;
        table.doubleAction = @selector(activate:);
        scroll.documentView = table;
        [content addSubview:scroll];

        browser_.panel = p;
        browser_.field = field;
        browser_.table = table;
        browser_.status = status;
        browser_.rows = @[];
    }

    // Help panel: dark, HUD colours, two columns (keys, action) per section.
    void buildHelp() {
        NSColor* (^rgb)(int, int, int) = ^(int r, int g, int b) {
            return [NSColor colorWithSRGBRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:1];
        };
        NSFont* font = [NSFont systemFontOfSize:13];
        NSFont* bold = [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold];
        NSString* (^str)(const std::string&) = ^(const std::string& s) {
            return [NSString stringWithUTF8String:s.c_str()];
        };
        CGFloat keyW = 0;
        for (const auto& sec : helpSections_)
            for (const auto& row : sec.rows)
                keyW = std::max(keyW, [str(row.first) sizeWithAttributes:@{NSFontAttributeName : font}].width);

        NSMutableParagraphStyle* para = [NSMutableParagraphStyle new];
        para.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentLeft location:keyW + 24 options:@{}] ];
        para.headIndent = keyW + 24;
        para.lineSpacing = 3;
        NSMutableParagraphStyle* head = [NSMutableParagraphStyle new];
        head.paragraphSpacingBefore = 12;
        head.paragraphSpacing = 4;

        NSMutableAttributedString* text = [NSMutableAttributedString new];
        auto append = [&](NSString* s, NSDictionary* attrs) {
            [text appendAttributedString:[[NSAttributedString alloc] initWithString:s attributes:attrs]];
        };
        bool first = true;
        for (const auto& sec : helpSections_) {
            NSMutableParagraphStyle* h = [head mutableCopy];
            if (first) h.paragraphSpacingBefore = 0;
            first = false;
            append([str(sec.title) stringByAppendingString:@"\n"],
                   @{NSFontAttributeName : bold, NSForegroundColorAttributeName : rgb(255, 186, 110),
                     NSKernAttributeName : @1.0, NSParagraphStyleAttributeName : h});
            for (const auto& row : sec.rows) {
                append(str(row.first), @{NSFontAttributeName : font, NSForegroundColorAttributeName : rgb(255, 205, 140),
                                         NSParagraphStyleAttributeName : para});
                append([@"\t" stringByAppendingString:[str(row.second) stringByAppendingString:@"\n"]],
                       @{NSFontAttributeName : font, NSForegroundColorAttributeName : rgb(205, 220, 245),
                         NSParagraphStyleAttributeName : para});
            }
        }
        if (text.length > 0) [text deleteCharactersInRange:NSMakeRange(text.length - 1, 1)];

        NSTextField* label = [NSTextField labelWithAttributedString:text];
        label.selectable = NO;
        NSSize size = label.fittingSize;
        const CGFloat pad = 20;
        NSRect frame = NSMakeRect(0, 0, size.width + 2 * pad, size.height + 2 * pad);
        if (!help_) {
            help_ = [[NSPanel alloc] initWithContentRect:frame
                                               styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskUtilityWindow
                                                 backing:NSBackingStoreBuffered
                                                   defer:NO];
            help_.releasedWhenClosed = NO;   // the close button just hides it
            help_.hidesOnDeactivate = NO;
            help_.floatingPanel = NO;        // an ordinary window: can sit behind, or on another screen
            help_.becomesKeyOnlyIfNeeded = YES;
            help_.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
            help_.backgroundColor = rgb(10, 17, 33);
            [help_ center];
            [help_ setFrameAutosaveName:@"StellarCartographyHelp"];  // reopen where it was left
        } else {
            [help_ setContentSize:frame.size];
        }
        help_.title = str(helpTitle_);
        NSView* content = [[NSView alloc] initWithFrame:frame];
        label.frameOrigin = NSMakePoint(pad, pad);
        [content addSubview:label];
        help_.contentView = content;
        if (const char* png = std::getenv("SC_HELP_PNG")) {  // testing: render the panel's contents
            content.wantsLayer = YES;
            content.layer.backgroundColor = help_.backgroundColor.CGColor;
            NSBitmapImageRep* rep = [content bitmapImageRepForCachingDisplayInRect:content.bounds];
            [content cacheDisplayInRect:content.bounds toBitmapImageRep:rep];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:str(png) atomically:YES];
        }
    }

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
    NSPanel* help_ = nil;
    SCBrowser* browser_ = nil;
    std::string browserTitle_ = "Find";
    std::vector<std::string> browserColumns_;
    std::string helpTitle_ = "Controls";
    std::vector<HelpSection> helpSections_;
    InputState input_;
    bool closeRequested_ = false;
};

}  // namespace

std::unique_ptr<Window> Window::create(const WindowDesc& desc) { return std::make_unique<CocoaWindow>(desc); }

}  // namespace sc::platform

namespace sc::platform {

void playSound(Sound sound) {
    // The system's own sounds, each loaded once and kept alive while it plays (NSSound stops
    // when released). A quick second press restarts it.
    static NSString* const dir = @"/System/Library/Components/CoreAudio.component/Contents/SharedSupport/SystemSounds/system/";
    static NSMutableDictionary<NSNumber*, NSSound*>* cache = [NSMutableDictionary dictionary];
    NSNumber* key = @(int(sound));
    NSSound* s = cache[key];
    if (!s) {
        NSArray<NSString*>* names = sound == Sound::Shutter       ? @[ @"Shutter.aif", @"Grab.aif" ]
                                    : sound == Sound::RecordStart ? @[ @"begin_record.caf" ]
                                                                  : @[ @"end_record.caf" ];
        for (NSString* name in names)
            if ((s = [[NSSound alloc] initWithContentsOfFile:[dir stringByAppendingString:name] byReference:YES])) break;
        if (!s) return;
        cache[key] = s;
    }
    [s stop];
    [s play];
}

}  // namespace sc::platform
