// Linux window (CocoaWindow.mm on macOS): the main window is GLFW's (X11, no client API, Vulkan
// presents to it); the help and star-browser windows are GTK3's. Both toolkits' events are pumped
// from pollEvents, in the engine's own loop.
//
// Coordinates: the engine works in points, pixels / contentScale. GLFW on X11 reports window
// positions in pixels, so mouse positions and drags are divided by the content scale (Xft.dpi / 96).

#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include "platform/Platform.h"
#include "rhi/RHI.h"

namespace sc::platform {
namespace {

using Clock = std::chrono::steady_clock;

constexpr float kClickSlop = 4.0f;  // points: further between press and release is a drag (main's kClickSlop)

// GLFW's key -> the engine's key code: printable keys as their lowercase character on the
// keyboard's layout (as Cocoa's charactersIgnoringModifiers), specials as Key::.
int keyFor(int key, int scancode) {
    switch (key) {
        case GLFW_KEY_LEFT: return Key::Left;
        case GLFW_KEY_RIGHT: return Key::Right;
        case GLFW_KEY_UP: return Key::Up;
        case GLFW_KEY_DOWN: return Key::Down;
        case GLFW_KEY_ESCAPE: return Key::Escape;
        case GLFW_KEY_SPACE: return Key::Space;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER: return '\r';
        case GLFW_KEY_TAB: return '\t';
        case GLFW_KEY_BACKSPACE: return 127;
        default: break;
    }
    if (const char* name = glfwGetKeyName(key, scancode); name && name[0] && !name[1]) {
        const unsigned char c = static_cast<unsigned char>(name[0]);
        if (c < 128) return std::tolower(c);
    }
    return -1;
}

// Builds and shows the GTK panels. GTK is optional at run time: without a display it can reach,
// the panels are simply unavailable.
bool gtkReady() {
    static const bool ready = [] {
        if (!gtk_init_check(nullptr, nullptr)) {
            std::fprintf(stderr, "warning: GTK could not start; the help and find windows are unavailable\n");
            return false;
        }
        g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, nullptr);
        return true;
    }();
    return ready;
}

void pumpGtk() {
    while (gtk_events_pending()) gtk_main_iteration_do(FALSE);
}

// Writes a widget's current look to a PNG (testing: SC_HELP_PNG, SC_BROWSER_PNG).
void widgetToPNG(GtkWidget* w, const char* path) {
    pumpGtk();
    gtk_container_check_resize(GTK_CONTAINER(w));  // lay it out now if it has not been yet
    const int width = gtk_widget_get_allocated_width(w), height = gtk_widget_get_allocated_height(w);
    if (width <= 1 || height <= 1) return;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t* cr = cairo_create(s);
    gtk_widget_draw(w, cr);
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, path);
    cairo_surface_destroy(s);
}

std::string markupEscape(const std::string& s) {
    gchar* e = g_markup_escape_text(s.c_str(), -1);
    std::string out = e;
    g_free(e);
    return out;
}

class LinuxWindow final : public Window {
public:
    explicit LinuxWindow(const WindowDesc& d) {
        // No X input method for GLFW: the main window takes single-key commands, never text, and
        // IBus's XIM replays a key when a window maps (H showed the help, then the replayed H hid
        // it). GTK's panels use their own IM module, so typing in the search field is unaffected.
        setenv("XMODIFIERS", "@im=none", 1);
        if (!glfwInit()) throw std::runtime_error("GLFW could not start (no X display?)");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        // Hidden until the first pollEvents (the frame loop's start): the app loads its data
        // after making the window, and a mapped window that answers nothing for seconds shows
        // black and draws the desktop's "not responding" dialog.
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        float sx = 1, sy = 1;
        if (GLFWmonitor* m = glfwGetPrimaryMonitor()) glfwGetMonitorContentScale(m, &sx, &sy);
        window_ = glfwCreateWindow(int(std::lround(d.width * sx)), int(std::lround(d.height * sy)), d.title.c_str(), nullptr, nullptr);
        if (!window_) throw std::runtime_error("GLFW could not create the window");
        glfwSetWindowUserPointer(window_, this);
        glfwSetKeyCallback(window_, onKey);
        glfwSetMouseButtonCallback(window_, onButton);
        glfwSetCursorPosCallback(window_, onCursor);
        glfwSetScrollCallback(window_, onScroll);
        glfwSetWindowFocusCallback(window_, onFocus);
        surface_.display = glfwGetX11Display();
        surface_.window = glfwGetX11Window(window_);
        glfwGetCursorPos(window_, &lastX_, &lastY_);
        if (d.fullscreen) toggleFullscreen();
    }

    ~LinuxWindow() override {
        if (help_) gtk_widget_destroy(help_);
        if (browser_) gtk_widget_destroy(browser_);
        glfwDestroyWindow(window_);
        glfwTerminate();
    }

    void pollEvents() override {
        if (!shown_) {
            glfwShowWindow(window_);
            shown_ = true;
        }
        input_.beginFrame();
        glfwPollEvents();
        if (help_ || browser_) pumpGtk();
        // A star chosen in the browser: hand the keyboard back to the main window.
        if (input_.browserActivated >= 0) glfwFocusWindow(window_);
    }

    bool shouldClose() const override { return glfwWindowShouldClose(window_); }
    void* nativeSurface() override { return &surface_; }
    uint32_t pixelWidth() const override {
        int w, h;
        glfwGetFramebufferSize(window_, &w, &h);
        return uint32_t(std::max(w, 0));
    }
    uint32_t pixelHeight() const override {
        int w, h;
        glfwGetFramebufferSize(window_, &w, &h);
        return uint32_t(std::max(h, 0));
    }
    float contentScale() const override {
        float sx = 1, sy = 1;
        glfwGetWindowContentScale(window_, &sx, &sy);
        return std::max(sx, 0.25f);
    }
    void setTitle(const std::string& t) override { glfwSetWindowTitle(window_, t.c_str()); }

    void toggleFullscreen() override {
        if (isFullscreen()) {
            glfwSetWindowMonitor(window_, nullptr, savedX_, savedY_, savedW_, savedH_, 0);
            return;
        }
        GLFWmonitor* m = monitor();
        if (!m) return;
        glfwGetWindowPos(window_, &savedX_, &savedY_);
        glfwGetWindowSize(window_, &savedW_, &savedH_);
        const GLFWvidmode* mode = glfwGetVideoMode(m);
        glfwSetWindowMonitor(window_, m, 0, 0, mode->width, mode->height, mode->refreshRate);
    }
    bool isFullscreen() const override { return glfwGetWindowMonitor(window_) != nullptr; }
    double refreshInterval() const override {
        GLFWmonitor* m = monitor();
        const GLFWvidmode* mode = m ? glfwGetVideoMode(m) : nullptr;
        return mode && mode->refreshRate > 0 ? 1.0 / mode->refreshRate : 0.0;
    }
    const InputState& input() const override { return input_; }

    // ---- help window ----
    void setHelp(const std::string& title, const std::vector<HelpSection>& sections) override {
        helpTitle_ = title;
        helpSections_ = sections;
        if (help_) buildHelpContents();
    }
    void showHelp(bool show) override {
        if (show) {
            if (!help_ && !buildHelp()) return;
            gtk_widget_show_all(help_);
            raise(help_);
            if (helpX_ >= 0) gtk_window_move(GTK_WINDOW(help_), helpX_, helpY_);
            pumpGtk();
            if (const char* png = std::getenv("SC_HELP_PNG")) widgetToPNG(help_, png);
        } else if (help_ && gtk_widget_get_visible(help_)) {
            gtk_window_get_position(GTK_WINDOW(help_), &helpX_, &helpY_);  // reopen where it was left
            gtk_widget_hide(help_);
        }
    }
    bool helpShown() const override { return help_ && gtk_widget_get_visible(help_); }

    // ---- browser window ----
    void setBrowserColumns(const std::string& title, const std::vector<std::string>& columns) override {
        browserTitle_ = title;
        browserColumns_ = columns;
    }
    void setBrowserResults(const std::vector<std::vector<std::string>>& rows, const std::string& status) override {
        if (!browser_ && !buildBrowser()) return;
        // Replacing the rows must not read as the user picking one: keep the selected index (as
        // NSTableView's reloadData does) without reporting it.
        GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(table_));
        int selected = selectedRow();
        g_signal_handler_block(sel, selectionHandler_);
        gtk_list_store_clear(store_);
        const int n = int(browserColumns_.size());
        for (const auto& r : rows) {
            GtkTreeIter it;
            gtk_list_store_append(store_, &it);
            for (int c = 0; c < n; ++c)
                gtk_list_store_set(store_, &it, c, c < int(r.size()) ? r[size_t(c)].c_str() : "", -1);
        }
        if (selected >= 0 && selected < int(rows.size())) selectRow(selected);
        g_signal_handler_unblock(sel, selectionHandler_);
        gtk_label_set_text(GTK_LABEL(status_), status.c_str());
        if (const char* png = std::getenv("SC_BROWSER_PNG")) {  // testing: the panel's contents
            gtk_widget_show_all(browser_);
            if (!rows.empty()) selectRow(0);
            widgetToPNG(browser_, png);
            std::fprintf(stderr, "browser: %zu rows, status '%s'\n", rows.size(), status.c_str());
        }
    }
    void showBrowser(bool show) override {
        if (show) {
            if (!browser_ && !buildBrowser()) return;
            gtk_widget_show_all(browser_);
            raise(browser_);
            gtk_window_present_with_time(GTK_WINDOW(browser_), gdk_x11_get_server_time(gtk_widget_get_window(browser_)));
            gtk_widget_grab_focus(field_);
            gtk_editable_select_region(GTK_EDITABLE(field_), 0, -1);
        } else if (browser_) {
            gtk_widget_hide(browser_);
        }
    }
    bool browserShown() const override { return browser_ && gtk_widget_get_visible(browser_); }

private:
    static LinuxWindow* self(GLFWwindow* w) { return static_cast<LinuxWindow*>(glfwGetWindowUserPointer(w)); }

    static void onKey(GLFWwindow* w, int key, int scancode, int action, int mods) {
        InputState& in = self(w)->input_;
        in.shift = (mods & GLFW_MOD_SHIFT) != 0;
        if (key == GLFW_KEY_LEFT_SHIFT || key == GLFW_KEY_RIGHT_SHIFT) in.shift = action != GLFW_RELEASE;
        const int k = keyFor(key, scancode);
        if (k < 0) return;
        if (action == GLFW_PRESS) in.pressed[size_t(k)] = true;
        in.down[size_t(k)] = action != GLFW_RELEASE;
    }

    static void onButton(GLFWwindow* w, int button, int action, int mods) {
        LinuxWindow* s = self(w);
        InputState& in = s->input_;
        in.shift = (mods & GLFW_MOD_SHIFT) != 0;
        if (button == GLFW_MOUSE_BUTTON_RIGHT) {
            in.rightDown = action == GLFW_PRESS;
            return;
        }
        if (button != GLFW_MOUSE_BUTTON_LEFT) return;
        if (action == GLFW_PRESS) {
            in.leftDown = true;
            in.dragSincePress = 0;
            return;
        }
        in.leftDown = false;
        if (in.dragSincePress > kClickSlop) return;  // that was a drag, not a click
        double x, y;
        glfwGetCursorPos(w, &x, &y);
        const float scale = s->contentScale();
        const float px = float(x) / scale, py = float(y) / scale;
        // A second click soon after, close by: a double click (X11 reports no click count).
        const auto now = Clock::now();
        const bool twice = now - s->lastClick_ < std::chrono::milliseconds(s->doubleClickMs()) &&
                           std::hypot(px - s->lastClickX_, py - s->lastClickY_) <= kClickSlop;
        in.clicked = true;
        in.doubleClicked = twice;
        in.clickX = px;
        in.clickY = py;
        s->lastClick_ = twice ? Clock::time_point{} : now;  // a third click starts afresh
        s->lastClickX_ = px, s->lastClickY_ = py;
    }

    static void onCursor(GLFWwindow* w, double x, double y) {
        LinuxWindow* s = self(w);
        InputState& in = s->input_;
        const float scale = s->contentScale();
        const float dx = float(x - s->lastX_) / scale, dy = float(y - s->lastY_) / scale;
        s->lastX_ = x, s->lastY_ = y;
        if (!in.leftDown && !in.rightDown) return;
        in.mouseDX += dx;
        in.mouseDY += dy;
        if (in.leftDown) in.dragSincePress += std::hypot(dx, dy);
    }

    static void onScroll(GLFWwindow* w, double, double dy) {
        self(w)->input_.scrollY += float(dy) * 8.0f;  // wheel lines -> roughly trackpad points (as on macOS)
    }

    // Focus left mid-drag: the button-up goes elsewhere, so let go of the buttons here.
    static void onFocus(GLFWwindow* w, int focused) {
        if (!focused) {
            InputState& in = self(w)->input_;
            in.leftDown = in.rightDown = false;
            in.down.fill(false);
        }
    }

    // The monitor the window is mostly on (GLFW has no direct query).
    GLFWmonitor* monitor() const {
        if (GLFWmonitor* m = glfwGetWindowMonitor(window_)) return m;
        int count = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        int wx, wy, ww, wh;
        glfwGetWindowPos(window_, &wx, &wy);
        glfwGetWindowSize(window_, &ww, &wh);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        int bestArea = 0;
        for (int i = 0; i < count; ++i) {
            int mx, my;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
            const int ox = std::max(0, std::min(wx + ww, mx + mode->width) - std::max(wx, mx));
            const int oy = std::max(0, std::min(wy + wh, my + mode->height) - std::max(wy, my));
            if (ox * oy > bestArea) best = monitors[i], bestArea = ox * oy;
        }
        return best;
    }

    int doubleClickMs() const {
        int ms = 400;
        if (gtkReady()) g_object_get(gtk_settings_get_default(), "gtk-double-click-time", &ms, nullptr);
        return ms;
    }

    // The panels belong to the main window: transient for it, so the window manager keeps them
    // above it (also when it is fullscreen, where mutter would otherwise not show them at all)
    // and does not hold them back as focus stealers. GTK cannot name a foreign parent, so the
    // hint goes on the realized X window directly.
    void attachToMain(GtkWidget* w) {
        gtk_widget_realize(w);
        Display* dpy = GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(w));
        XSetTransientForHint(dpy, GDK_WINDOW_XID(gtk_widget_get_window(w)), surface_.window);
    }

    // Brings a shown panel to the top (a hidden-then-shown window keeps its old stacking).
    static void raise(GtkWidget* w) {
        if (GdkWindow* g = gtk_widget_get_window(w)) gdk_window_raise(g);
    }

    // ---- help window: dark, HUD colours, two columns (keys, action) per section ----
    bool buildHelp() {
        if (!gtkReady()) return false;
        help_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_type_hint(GTK_WINDOW(help_), GDK_WINDOW_TYPE_HINT_UTILITY);
        gtk_window_set_focus_on_map(GTK_WINDOW(help_), FALSE);  // the keyboard stays with the main window
        gtk_window_set_resizable(GTK_WINDOW(help_), FALSE);
        gtk_window_set_position(GTK_WINDOW(help_), GTK_WIN_POS_CENTER);
        // The close button only hides it.
        g_signal_connect(help_, "delete-event", G_CALLBACK(+[](GtkWidget* w, GdkEvent*, gpointer data) -> gboolean {
                             auto* s = static_cast<LinuxWindow*>(data);
                             gtk_window_get_position(GTK_WINDOW(w), &s->helpX_, &s->helpY_);
                             gtk_widget_hide(w);
                             return TRUE;
                         }),
                         this);
        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css, "window.sc-help { background-color: rgb(10,17,33); }", -1, nullptr);
        gtk_style_context_add_provider(gtk_widget_get_style_context(help_), GTK_STYLE_PROVIDER(css),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        gtk_style_context_add_class(gtk_widget_get_style_context(help_), "sc-help");
        g_object_unref(css);
        buildHelpContents();
        attachToMain(help_);
        return true;
    }

    void buildHelpContents() {
        gtk_window_set_title(GTK_WINDOW(help_), helpTitle_.c_str());
        if (GtkWidget* old = gtk_bin_get_child(GTK_BIN(help_))) gtk_widget_destroy(old);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
        gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
        g_object_set(grid, "margin", 20, nullptr);
        int row = 0;
        for (const auto& sec : helpSections_) {
            GtkWidget* title = gtk_label_new(nullptr);
            const std::string m = "<span font_weight='600' font_size='small' letter_spacing='1024' foreground='#FFBA6E'>" +
                                  markupEscape(sec.title) + "</span>";
            gtk_label_set_markup(GTK_LABEL(title), m.c_str());
            gtk_widget_set_halign(title, GTK_ALIGN_START);
            if (row > 0) gtk_widget_set_margin_top(title, 12);
            gtk_widget_set_margin_bottom(title, 4);
            gtk_grid_attach(GTK_GRID(grid), title, 0, row++, 2, 1);
            for (const auto& [keys, action] : sec.rows) {
                GtkWidget* k = gtk_label_new(nullptr);
                gtk_label_set_markup(GTK_LABEL(k), ("<span foreground='#FFCD8C'>" + markupEscape(keys) + "</span>").c_str());
                gtk_widget_set_halign(k, GTK_ALIGN_START);
                gtk_widget_set_valign(k, GTK_ALIGN_START);
                GtkWidget* a = gtk_label_new(nullptr);
                gtk_label_set_markup(GTK_LABEL(a), ("<span foreground='#CDDCF5'>" + markupEscape(action) + "</span>").c_str());
                gtk_widget_set_halign(a, GTK_ALIGN_START);
                gtk_label_set_xalign(GTK_LABEL(a), 0.0f);
                gtk_label_set_line_wrap(GTK_LABEL(a), TRUE);
                gtk_label_set_max_width_chars(GTK_LABEL(a), 80);
                gtk_grid_attach(GTK_GRID(grid), k, 0, row, 1, 1);
                gtk_grid_attach(GTK_GRID(grid), a, 1, row++, 1, 1);
            }
        }
        gtk_container_add(GTK_CONTAINER(help_), grid);
        if (gtk_widget_get_visible(help_)) gtk_widget_show_all(help_);
    }

    // ---- browser window: a search field above a results table ----
    int selectedRow() const {
        GtkTreeModel* model;
        GtkTreeIter it;
        if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(table_)), &model, &it)) return -1;
        GtkTreePath* path = gtk_tree_model_get_path(model, &it);
        const int row = gtk_tree_path_get_indices(path)[0];
        gtk_tree_path_free(path);
        return row;
    }

    void selectRow(int row) {
        GtkTreePath* path = gtk_tree_path_new_from_indices(row, -1);
        gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(table_)), path);
        gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(table_), path, nullptr, FALSE, 0, 0);
        gtk_tree_path_free(path);
    }

    bool buildBrowser() {
        if (!gtkReady()) return false;
        browser_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(browser_), browserTitle_.c_str());
        gtk_window_set_type_hint(GTK_WINDOW(browser_), GDK_WINDOW_TYPE_HINT_UTILITY);
        gtk_window_set_default_size(GTK_WINDOW(browser_), 760, 460);
        gtk_window_set_position(GTK_WINDOW(browser_), GTK_WIN_POS_CENTER);
        g_signal_connect(browser_, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), nullptr);

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        g_object_set(box, "margin", 12, nullptr);
        field_ = gtk_search_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(field_),
                                       "Star name, designation, HIP / HD number or constellation  (* and ? wildcards)");
        // "changed" rather than "search-changed": every keystroke, without the entry's delay.
        g_signal_connect(field_, "changed", G_CALLBACK(+[](GtkEditable* e, gpointer data) {
                             auto* s = static_cast<LinuxWindow*>(data);
                             s->input_.browserQuery = gtk_entry_get_text(GTK_ENTRY(e));
                             s->input_.browserQueryChanged = true;
                         }),
                         this);
        g_signal_connect(field_, "key-press-event", G_CALLBACK(onFieldKey), this);
        gtk_box_pack_start(GTK_BOX(box), field_, FALSE, FALSE, 0);

        const int n = int(browserColumns_.size());
        std::vector<GType> types(size_t(std::max(n, 1)), G_TYPE_STRING);
        store_ = gtk_list_store_newv(std::max(n, 1), types.data());
        table_ = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store_));
        g_object_unref(store_);  // the view holds it
        gtk_tree_view_set_enable_search(GTK_TREE_VIEW(table_), FALSE);
        static const int kWidths[] = {160, 100, 120, 100};
        for (int i = 0; i < n; ++i) {
            // Columns whose title starts with '>' are right-aligned (numbers).
            std::string t = browserColumns_[size_t(i)];
            const bool right = !t.empty() && t[0] == '>';
            if (right) t.erase(0, 1);
            GtkCellRenderer* cell = gtk_cell_renderer_text_new();
            g_object_set(cell, "ellipsize", PANGO_ELLIPSIZE_END, "xalign", right ? 1.0f : 0.0f, nullptr);
            GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(t.c_str(), cell, "text", i, nullptr);
            gtk_tree_view_column_set_resizable(col, TRUE);
            gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
            gtk_tree_view_column_set_fixed_width(col, right ? (i + 1 == n ? 50 : 80) : (i < 4 ? kWidths[i] : 100));
            gtk_tree_view_column_set_min_width(col, 40);
            if (right) gtk_tree_view_column_set_alignment(col, 1.0f);
            if (i + 1 == n) gtk_tree_view_column_set_expand(col, TRUE);
            gtk_tree_view_append_column(GTK_TREE_VIEW(table_), col);
        }
        selectionHandler_ = g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(table_)), "changed",
                                             G_CALLBACK(+[](GtkTreeSelection*, gpointer data) {
                                                 auto* s = static_cast<LinuxWindow*>(data);
                                                 if (int row = s->selectedRow(); row >= 0) s->input_.browserSelected = row;
                                             }),
                                             this);
        g_signal_connect(table_, "row-activated", G_CALLBACK(+[](GtkTreeView*, GtkTreePath* path, GtkTreeViewColumn*, gpointer data) {
                             static_cast<LinuxWindow*>(data)->input_.browserActivated = gtk_tree_path_get_indices(path)[0];
                         }),
                         this);
        GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(scroll), table_);
        gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

        status_ = gtk_label_new("");
        gtk_widget_set_halign(status_, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(status_), "dim-label");
        gtk_box_pack_start(GTK_BOX(box), status_, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(browser_), box);
        attachToMain(browser_);
        return true;
    }

    // Arrow keys move through the results and Return chooses, without leaving the search field;
    // Esc in an empty field closes the browser.
    static gboolean onFieldKey(GtkWidget*, GdkEventKey* e, gpointer data) {
        auto* s = static_cast<LinuxWindow*>(data);
        const int n = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(s->store_), nullptr);
        int row = s->selectedRow();
        switch (e->keyval) {
            case GDK_KEY_Down:
            case GDK_KEY_Up:
                if (n == 0) return TRUE;
                row = e->keyval == GDK_KEY_Down ? std::min(n - 1, row + 1) : std::max(0, row - 1);
                s->selectRow(row);
                return TRUE;
            case GDK_KEY_Return:
            case GDK_KEY_KP_Enter:
                if (n > 0) s->input_.browserActivated = row >= 0 ? row : 0;
                return TRUE;
            case GDK_KEY_Escape:
                if (gtk_entry_get_text_length(GTK_ENTRY(s->field_)) == 0) {
                    gtk_widget_hide(s->browser_);
                    return TRUE;
                }
                return FALSE;  // the search entry clears itself
            default: return FALSE;
        }
    }

    GLFWwindow* window_ = nullptr;
    rhi::XlibSurface surface_;
    InputState input_;
    double lastX_ = 0, lastY_ = 0;
    Clock::time_point lastClick_{};
    float lastClickX_ = 0, lastClickY_ = 0;
    int savedX_ = 0, savedY_ = 0, savedW_ = 1600, savedH_ = 900;
    bool shown_ = false;  // mapped (on the first pollEvents)

    GtkWidget* help_ = nullptr;
    int helpX_ = -1, helpY_ = -1;
    std::string helpTitle_ = "Controls";
    std::vector<HelpSection> helpSections_;

    GtkWidget* browser_ = nullptr;
    GtkWidget* field_ = nullptr;
    GtkWidget* table_ = nullptr;
    GtkWidget* status_ = nullptr;
    GtkListStore* store_ = nullptr;
    gulong selectionHandler_ = 0;
    std::string browserTitle_ = "Find";
    std::vector<std::string> browserColumns_;
};

}  // namespace

std::unique_ptr<Window> Window::create(const WindowDesc& desc) { return std::make_unique<LinuxWindow>(desc); }

}  // namespace sc::platform
