#include "overlay.hpp"
#include "log.hpp"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace br {
namespace {
namespace G = Gdiplus;
constexpr wchar_t kClass[] = L"BuckshotRadarOverlay";
constexpr int kCanvasW = 468;
constexpr int kPanelX = 8;
constexpr int kPanelW = 452;
constexpr int kPanelY = 8;
constexpr int kContentX = 32; // canvas coordinates; 24 px inside panel
constexpr int kCardW = 46;
constexpr int kCardH = 78;
constexpr int kCardGap = 5;
constexpr int kCardsPerRow = 8;
// Only the header is interactive. Everything else keeps HTTRANSPARENT so a
// click on the cards/body continues to the game, not to this window.
constexpr int kDragLeft = 16;
constexpr int kDragRight = kCanvasW - 16;
constexpr int kDragTop = 18;
constexpr int kDragBottom = 112;
constexpr int kRefreshX = kContentX + (kPanelW - 48) - 96;
constexpr int kRefreshY = 8;
constexpr int kRefreshW = 96;
constexpr int kRefreshH = 30;

bool is_drag_zone(POINT client) {
    return client.x >= kDragLeft && client.x < kDragRight &&
           client.y >= kDragTop && client.y < kDragBottom;
}

const wchar_t* displayText(FeedStatus s) {
    switch (s) {
        case FeedStatus::WaitingForGame: return L"等待游戏";
        case FeedStatus::Denied: return L"需要管理员";
        case FeedStatus::Searching: return L"正在定位弹匣";
        case FeedStatus::Ready: return L"已同步";
        case FeedStatus::Empty: return L"等待下一轮";
    }
    return L"未知状态";
}

void addRoundRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    path.AddArc(x, y, r * 2, r * 2, 180.0f, 90.0f);
    path.AddArc(x + w - r * 2, y, r * 2, r * 2, 270.0f, 90.0f);
    path.AddArc(x + w - r * 2, y + h - r * 2, r * 2, r * 2, 0.0f, 90.0f);
    path.AddArc(x, y + h - r * 2, r * 2, r * 2, 90.0f, 90.0f);
    path.CloseFigure();
}

void fillRound(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& c) {
    Gdiplus::GraphicsPath p;
    addRoundRect(p, x, y, w, h, r);
    Gdiplus::SolidBrush b(c);
    g.FillPath(&b, &p);
}

void strokeRound(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& c, float width = 1.0f) {
    Gdiplus::GraphicsPath p;
    addRoundRect(p, x, y, w, h, r);
    Gdiplus::Pen pen(c, width);
    g.DrawPath(&pen, &p);
}

void text(Gdiplus::Graphics& g, const wchar_t* s, const Gdiplus::Font& f, const Gdiplus::Color& c, float x, float y) {
    Gdiplus::SolidBrush b(c);
    g.DrawString(s, -1, &f, Gdiplus::PointF(x, y), &b);
}

void textCentered(Gdiplus::Graphics& g, const wchar_t* s, const Gdiplus::Font& f, const Gdiplus::Color& c,
                  float x, float y, float w, float h) {
    Gdiplus::SolidBrush b(c);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    g.DrawString(s, -1, &f, Gdiplus::RectF(x, y, w, h), &fmt, &b);
}

struct GameWindowSearch {
    DWORD pid;
    HWND found;
};

BOOL CALLBACK find_game_window(HWND hwnd, LPARAM lp) {
    auto* s = reinterpret_cast<GameWindowSearch*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != s->pid || !IsWindowVisible(hwnd)) return TRUE;
    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 255);
    if (title[0] == 0) return TRUE;
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return TRUE;
    if (r.right - r.left < 400 || r.bottom - r.top < 300) return TRUE;
    s->found = hwnd;
    return FALSE;
}

Gdiplus::Color tint(const Gdiplus::Color& c, BYTE alpha) {
    return Gdiplus::Color(alpha, c.GetR(), c.GetG(), c.GetB());
}

} // namespace

Overlay::~Overlay() {
    if (hwnd_) DestroyWindow(hwnd_);
    if (gdiplus_ready_) Gdiplus::GdiplusShutdown(gdiplus_token_);
}

bool Overlay::create(HINSTANCE instance) {
    instance_ = instance;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gdiplus_token_, &input, nullptr) != Gdiplus::Ok) return false;
    gdiplus_ready_ = true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = kClass;
    wc.hCursor = nullptr;
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc)) return false;
    // Deliberately no WS_EX_TRANSPARENT: WM_NCHITTEST below makes the whole
    // body transparent and returns HTCLIENT only for the draggable header.
    // A fully WS_EX_TRANSPARENT window can never receive the drag gesture.
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kClass, L"Buckshot Radar", WS_POPUP, 0, 0, kCanvasW, 380,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) return false;
    snapshot_.status = FeedStatus::WaitingForGame;
    snapshot_.detail = "waiting for game";
    paint();
    return true;
}

void Overlay::update(const FeedSnapshot& snapshot) {
    const DWORD now = GetTickCount();
    bool repaint = false;
    if (refresh_flash_until_ != 0 && static_cast<LONG>(now - refresh_flash_until_) >= 0) {
        refresh_flash_until_ = 0;
        repaint = true;
    }
    if (snapshot.revision == snapshot_.revision && snapshot.status == snapshot_.status) {
        if (repaint && visible_) paint();
        return;
    }
    snapshot_ = snapshot;
    if (visible_) paint();
}

bool Overlay::take_refresh_request() {
    const bool requested = refresh_requested_;
    refresh_requested_ = false;
    return requested;
}

void Overlay::toggle() {
    visible_ = !visible_;
    if (visible_) {
        paint();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

LRESULT CALLBACK Overlay::window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCHITTEST) {
        POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ScreenToClient(hwnd, &p);
        if (self && PtInRect(&self->refresh_rect_, p)) return HTCLIENT;
        return is_drag_zone(p) ? HTCLIENT : HTTRANSPARENT;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_SETCURSOR && self && LOWORD(lp) == HTCLIENT) {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        if (PtInRect(&self->refresh_rect_, p)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        if (is_drag_zone(p)) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return TRUE;
        }
    }
    if (msg == WM_LBUTTONDOWN && self) {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        if (PtInRect(&self->refresh_rect_, p)) {
            // Never block the UI on ReadProcessMemory: just queue the request
            // here. The message loop hands it to the reader worker, which
            // invalidates its cached candidate and starts a new scan.
            self->refresh_requested_ = true;
            self->refresh_flash_until_ = GetTickCount() + 240;
            self->paint();
            BR_INFO("Manual refresh button clicked; request queued for the reader worker.");
            return 0;
        }
        self->dragging_ = true;
        GetCursorPos(&self->drag_cursor_start_);
        RECT r{};
        GetWindowRect(hwnd, &r);
        self->drag_window_start_ = {r.left, r.top};
        SetCapture(hwnd);
        return 0;
    }
    if (msg == WM_MOUSEMOVE && self && self->dragging_) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const int w = self->last_width_ > 0 ? self->last_width_ : kCanvasW;
        const int h = self->last_height_ > 0 ? self->last_height_ : 380;
        int x = self->drag_window_start_.x + cursor.x - self->drag_cursor_start_.x;
        int y = self->drag_window_start_.y + cursor.y - self->drag_cursor_start_.y;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        const HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(mon, &mi)) {
            x = std::clamp(x, static_cast<int>(mi.rcWork.left),
                           std::max(static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right - w)));
            y = std::clamp(y, static_cast<int>(mi.rcWork.top),
                           std::max(static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom - h)));
        }
        self->manual_position_ = {x, y};
        self->user_positioned_ = true;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    if (msg == WM_LBUTTONUP && self && self->dragging_) {
        self->dragging_ = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    }
    if (msg == WM_CAPTURECHANGED && self) {
        self->dragging_ = false;
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Overlay::paint() {
    if (!hwnd_) return;
    const FeedStatus st = snapshot_.status;
    const size_t n = snapshot_.shells.size();
    const bool ready = st == FeedStatus::Ready && n > 0;
    const int rows = ready ? static_cast<int>((n + kCardsPerRow - 1) / kCardsPerRow) : 1;
    const int orderTitleY = 233;
    const int cardsY = 257;
    const int footerTop = ready ? cardsY + rows * (kCardH + 8) + 10 : 306;
    const int panelH = footerTop + 46;
    const int canvasH = panelH + 12;

    Gdiplus::Bitmap bmp(kCanvasW, canvasH, PixelFormat32bppPARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    const WCHAR* family = L"Microsoft YaHei UI";
    Gdiplus::Font brand(family, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font title(family, 31.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font subtitle(family, 12.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font label(family, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font tiny(family, 10.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font hero(family, 30.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font cardType(family, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font cardNum(family, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    // Soft outer shadow plus a nearly-opaque charcoal plate. Everything outside
    // the rounded plate is fully transparent (no always-on-top rectangle halo).
    fillRound(g, kPanelX + 4, kPanelY + 5, kPanelW, panelH, 16, Gdiplus::Color(95, 0, 0, 0));
    fillRound(g, kPanelX, kPanelY, kPanelW, panelH, 16, Gdiplus::Color(247, 17, 20, 27));
    strokeRound(g, kPanelX + 0.5f, kPanelY + 0.5f, kPanelW - 1, panelH - 1, 16,
                Gdiplus::Color(255, 63, 70, 84), 1.0f);

    const Gdiplus::Color warm(255, 242, 234, 214);
    const Gdiplus::Color muted(255, 145, 155, 170);
    const Gdiplus::Color amber(255, 238, 177, 98);
    const Gdiplus::Color red(255, 255, 123, 99);
    const Gdiplus::Color blue(255, 125, 192, 229);
    Gdiplus::Color accent = amber;
    if (st == FeedStatus::Ready) accent = (snapshot_.shells.front() == Shell::Live) ? red : blue;
    else if (st == FeedStatus::Denied) accent = red;
    else if (st == FeedStatus::Empty) accent = blue;

    // Header: compact product mark and current state pill.
    Gdiplus::SolidBrush accentBrush(accent);
    g.FillRectangle(&accentBrush, kContentX, 29, 4, 15);
    text(g, L"BUCKSHOT RADAR", brand, amber, static_cast<float>(kContentX + 12), 27.0f);
    text(g, L"轮盘弹序", title, warm, static_cast<float>(kContentX - 1), 51.0f);
    text(g, L"STEAM 单人 / 联机   ·   只读内存观测", subtitle, muted, static_cast<float>(kContentX), 94.0f);
    {
        // Keep the pointer hint out of the footer: the right side is now a
        // real button. Right-align the hint opposite the product subtitle.
        Gdiplus::StringFormat hintFmt;
        hintFmt.SetAlignment(Gdiplus::StringAlignmentFar);
        hintFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush hintBrush(muted);
        g.DrawString(L"拖动标题  ·  Ctrl+Q 显隐", -1, &small,
                     Gdiplus::RectF(static_cast<float>(kContentX), 96.0f, static_cast<float>(kPanelW - 48), 20.0f),
                     &hintFmt, &hintBrush);
    }

    const wchar_t* pill = L"等待";
    if (st == FeedStatus::Ready) pill = L"实时";
    else if (st == FeedStatus::Searching) pill = L"扫描";
    else if (st == FeedStatus::Empty) pill = L"待装填";
    else if (st == FeedStatus::Denied) pill = L"需管理员";
    const float pillW = 82.0f;
    const float pillX = kCanvasW - kPanelX - 24 - pillW;
    fillRound(g, pillX, 33, pillW, 27, 13.5f, tint(accent, 28));
    strokeRound(g, pillX, 33, pillW, 27, 13.5f, tint(accent, 110), 1.0f);
    Gdiplus::SolidBrush dotBrush(accent);
    g.FillEllipse(&dotBrush, static_cast<Gdiplus::REAL>(pillX + 12), 43.0f, 7.0f, 7.0f);
    text(g, pill, small, accent, pillX + 25, 37.0f);

    g.FillRectangle(&accentBrush, kContentX, 120, kPanelW - 48, 1);

    // Main hero panel. It always reflects the snapshot, never a cached order.
    fillRound(g, kContentX, 137, kPanelW - 48, 78, 11, Gdiplus::Color(255, 28, 34, 44));
    strokeRound(g, kContentX + 0.5f, 137.5f, kPanelW - 49, 77, 11, Gdiplus::Color(255, 51, 60, 76), 1.0f);
    fillRound(g, kContentX + 1, 151, 4, 50, 2, accent);
    text(g, L"下一发", small, muted, static_cast<float>(kContentX + 20), 148.0f);

    if (ready) {
        const bool live = snapshot_.shells.front() == Shell::Live;
        text(g, live ? L"实弹" : L"空弹", hero, live ? red : blue, static_cast<float>(kContentX + 18), 163.0f);
        // A shell pictogram at the right of the hero panel.
        const float sx = kPanelX + kPanelW - 86;
        const float sy = 151;
        fillRound(g, sx, sy, 25, 47, 5, tint(accent, 255));
        fillRound(g, sx, sy + 31, 25, 16, 5, tint(accent, 190));
        fillRound(g, sx + 3, sy + 5, 6, 29, 3, Gdiplus::Color(100, 255, 255, 255));
        Gdiplus::Font count(family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        wchar_t counter[64]{};
        swprintf(counter, 63, L"第 1 / %zu 发", n);
        text(g, counter, count, muted, sx - 102, 174.0f);
    } else {
        text(g, displayText(st), hero, accent, static_cast<float>(kContentX + 18), 162.0f);
        const wchar_t* note = L"";
        if (st == FeedStatus::Searching) note = L"正在验证地址与弹种";
        else if (st == FeedStatus::Empty) note = L"等待系统重新装填";
        else if (st == FeedStatus::WaitingForGame) note = L"等待游戏进程";
        else if (st == FeedStatus::Denied) note = L"请以管理员身份运行";
        text(g, note, small, muted, static_cast<float>(kPanelX + kPanelW - 170), 174.0f);
    }

    if (ready) {
        text(g, L"击发顺序", label, warm, static_cast<float>(kContentX), static_cast<float>(orderTitleY));
        // Right aligned hint within the panel.
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentFar);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush hintBrush(muted);
        g.DrawString(L"由先到后  →", -1, &small, Gdiplus::RectF(kContentX, orderTitleY + 1, kPanelW - 48, 22), &fmt, &hintBrush);

        for (size_t i = 0; i < n; ++i) {
            const int col = static_cast<int>(i % kCardsPerRow);
            const int row = static_cast<int>(i / kCardsPerRow);
            const float x = static_cast<float>(kContentX + col * (kCardW + kCardGap));
            const float y = static_cast<float>(cardsY + row * (kCardH + 8));
            const bool live = snapshot_.shells[i] == Shell::Live;
            const Gdiplus::Color c = live ? red : blue;
            fillRound(g, x, y, kCardW, kCardH, 8, tint(c, live ? 36 : 28));
            strokeRound(g, x + 0.5f, y + 0.5f, kCardW - 1, kCardH - 1, 8, tint(c, i == 0 ? 235 : 112), i == 0 ? 1.6f : 1.0f);
            wchar_t num[8]{};
            swprintf(num, 7, L"%02zu", i + 1);
            textCentered(g, num, cardNum, tint(c, 210), x, y + 4, static_cast<float>(kCardW), 16);
            // Compact shell pictogram: rounded body, brass cap line and glint.
            const float sx = x + 13;
            const float sy = y + 22;
            Gdiplus::SolidBrush body(c);
            g.FillRectangle(&body, sx, sy + 4, 20.0f, 27.0f);
            g.FillEllipse(&body, sx, sy, 20.0f, 24.0f);
            g.FillRectangle(&body, sx, sy + 25, 20.0f, 6.0f);
            Gdiplus::SolidBrush shade(live ? Gdiplus::Color(95, 90, 25, 28) : Gdiplus::Color(95, 20, 50, 72));
            g.FillRectangle(&shade, sx, sy + 21, 20.0f, 4.0f);
            Gdiplus::SolidBrush glint(Gdiplus::Color(105, 255, 255, 255));
            g.FillEllipse(&glint, sx + 4, sy + 5, 4.0f, 9.0f);
            textCentered(g, live ? L"实弹" : L"空弹", cardType, c, x, y + 56, static_cast<float>(kCardW), 19);
        }
    } else {
        text(g, L"读取状态", label, warm, static_cast<float>(kContentX), static_cast<float>(orderTitleY));
        const wchar_t* info = L"尚未确认当前弹匣。";
        if (st == FeedStatus::Searching) info = L"正在扫描候选队列；地址或识别有歧义时宁可不显示，也不展示猜测顺序。";
        else if (st == FeedStatus::Empty) info = L"上一弹匣已清空。等待新回合装填后自动重新定位与解析。";
        else if (st == FeedStatus::WaitingForGame) info = L"启动游戏后会自动附加到进程并开始扫描；按 Ctrl+Q 可随时隐藏面板。";
        else if (st == FeedStatus::Denied) info = L"必须以管理员身份运行。请退出后右键本程序选择“以管理员身份运行”，仍失败请查看 logs 目录内的诊断日志。";
        Gdiplus::StringFormat wrap;
        Gdiplus::SolidBrush infoBrush(muted);
        g.DrawString(info, -1, &small, Gdiplus::RectF(static_cast<float>(kContentX), static_cast<float>(orderTitleY + 29),
                                                      static_cast<float>(kPanelW - 48), 44), &wrap, &infoBrush);
    }

    // Footer: no dynamic allocation, stays readable over a busy table.
    Gdiplus::Pen rule(Gdiplus::Color(255, 45, 53, 66), 1.0f);
    g.DrawLine(&rule, kContentX, footerTop, kPanelX + kPanelW - 24, footerTop);
    std::wstring footer;
    if (ready) footer = L"剩余 " + std::to_wstring(n) + L" 发   ·   队列热更新";
    else footer = L"不外推、不缓存过期弹序";
    text(g, footer.c_str(), small, muted, static_cast<float>(kContentX), static_cast<float>(footerTop + 14));
    // Manual refresh button. Only this rectangle (plus the drag header) is
    // clickable; WM_NCHITTEST leaves the bullet cards transparent to the game.
    refresh_rect_ = {kRefreshX, footerTop + kRefreshY, kRefreshX + kRefreshW, footerTop + kRefreshY + kRefreshH};
    const bool flash = refresh_flash_until_ != 0 && static_cast<LONG>(GetTickCount() - refresh_flash_until_) < 0;
    const float bx = static_cast<float>(refresh_rect_.left);
    const float by = static_cast<float>(refresh_rect_.top);
    fillRound(g, bx, by, static_cast<float>(kRefreshW), static_cast<float>(kRefreshH), 9,
              flash ? tint(amber, 64) : tint(amber, 24));
    strokeRound(g, bx + 0.5f, by + 0.5f, static_cast<float>(kRefreshW - 1), static_cast<float>(kRefreshH - 1), 9,
                tint(amber, flash ? 240 : 150), 1.0f);
    Gdiplus::Font buttonFont(family, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    const wchar_t* buttonLabel = st == FeedStatus::Searching ? L"刷新中…" : (flash ? L"已请求" : L"刷新");
    textCentered(g, buttonLabel, buttonFont, amber, bx, by, static_cast<float>(kRefreshW), static_cast<float>(kRefreshH));

    // Present premultiplied ARGB directly to DWM. The overlay never takes focus;
    // only its header handles pointer input for moving the panel.
    HBITMAP hbmp = nullptr;
    if (bmp.GetHBITMAP(Gdiplus::Color(0, 0, 0), &hbmp) != Gdiplus::Ok || !hbmp) return;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HGDIOBJ old = SelectObject(mem, hbmp);
    POINT dst{};
    RECT game{};
    GameWindowSearch search{snapshot_.pid, nullptr};
    if (snapshot_.pid) EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&search));
    if (search.found && GetWindowRect(search.found, &game) && game.right - game.left >= 400 && game.bottom - game.top >= 300) {
        dst.x = game.right - kCanvasW - 16;
        dst.y = game.top + 28;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        HMONITOR mon = MonitorFromRect(&game, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(mon, &mi)) {
            dst.x = std::clamp(dst.x, static_cast<LONG>(mi.rcWork.left), std::max(static_cast<LONG>(mi.rcWork.left), static_cast<LONG>(mi.rcWork.right - kCanvasW)));
            dst.y = std::clamp(dst.y, static_cast<LONG>(mi.rcWork.top), std::max(static_cast<LONG>(mi.rcWork.top), static_cast<LONG>(mi.rcWork.bottom - canvasH)));
        }
    } else {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        dst.x = work.right - kCanvasW - 16;
        dst.y = work.top + 28;
    }
    // Once the user drags the panel, keep its top-left across status changes,
    // Q toggles and subsequent auto-updates. Clamp the new taller/shorter
    // canvas to the same monitor's work area so it cannot vanish off-screen.
    if (user_positioned_) {
        dst = manual_position_;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        const POINT anchor{dst.x + kCanvasW / 2, dst.y + canvasH / 2};
        const HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(mon, &mi)) {
            dst.x = std::clamp(dst.x, static_cast<LONG>(mi.rcWork.left),
                               std::max(static_cast<LONG>(mi.rcWork.left), static_cast<LONG>(mi.rcWork.right - kCanvasW)));
            dst.y = std::clamp(dst.y, static_cast<LONG>(mi.rcWork.top),
                               std::max(static_cast<LONG>(mi.rcWork.top), static_cast<LONG>(mi.rcWork.bottom - canvasH)));
            manual_position_ = dst;
        }
    }
    last_width_ = kCanvasW;
    last_height_ = canvasH;
    POINT src{0, 0};
    SIZE size{kCanvasW, canvasH};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(hbmp);
    ReleaseDC(nullptr, screen);
    last_paint_tick_ = GetTickCount();
}

} // namespace br
