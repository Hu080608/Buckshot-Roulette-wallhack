#pragma once
#include "radar_engine.hpp"
#include <windows.h>

namespace br {
// A click-through, never-activated, per-pixel-alpha tool window. Rendering is
// done into a 32-bit PARGB DIB with GDI+, then presented with UpdateLayeredWindow.
class Overlay {
public:
    Overlay() = default;
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    bool create(HINSTANCE instance);
    void update(const FeedSnapshot& snapshot);
    void toggle();
    bool visible() const { return visible_; }
    HWND hwnd() const { return hwnd_; }
    // UI-thread handoff: the button sets a flag in window_proc, the main loop
    // consumes it and asks the reader worker for a fresh scan.
    bool take_refresh_request();
private:
    static LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    void paint();
    void place_over_game();
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool gdiplus_ready_ = false;
    ULONG_PTR gdiplus_token_ = 0;
    FeedSnapshot snapshot_;
    DWORD last_paint_tick_ = 0;
    // Dragging is manual rather than via a caption: this keeps the window
    // non-activating and lets only the header intercept the pointer.
    bool dragging_ = false;
    POINT drag_cursor_start_{};
    POINT drag_window_start_{};
    bool user_positioned_ = false;
    POINT manual_position_{};
    int last_width_ = 0;
    int last_height_ = 0;
    RECT refresh_rect_{};          // clickable footer button in client coordinates
    bool refresh_requested_ = false;
    DWORD refresh_flash_until_ = 0;
};
}
