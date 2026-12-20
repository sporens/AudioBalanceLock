#pragma once

#include <windows.h>
#include <algorithm>
#include <vector>

namespace MuteGlow {
inline std::vector<HWND> windows;
constexpr wchar_t ClassName[] = L"AudioBalanceLock.MuteGlow";
inline HWINEVENTHOOK reorderHook = nullptr;
inline bool checkPending = false;
constexpr UINT CheckOrder = WM_APP + 1;

// Explorer can raise either taskbar above a topmost, nonactivating window.
// Leave unrelated topmost windows alone and reuse the existing layered bitmap.
inline bool TaskbarAbove(HWND glow) {
    RECT bounds;
    if (!GetWindowRect(glow, &bounds)) return false;
    // Bound the walk in case other processes are changing the order concurrently.
    HWND current = glow;
    for (int i = 0; i < 256; ++i) {
        current = GetWindow(current, GW_HWNDPREV);
        if (!current) break;
        wchar_t name[32];
        if (!GetClassNameW(current, name, ARRAYSIZE(name)) ||
            (lstrcmpW(name, L"Shell_TrayWnd") && lstrcmpW(name, L"Shell_SecondaryTrayWnd"))) continue;
        RECT bar, overlap;
        if (IsWindowVisible(current) && GetWindowRect(current, &bar) &&
            IntersectRect(&overlap, &bounds, &bar)) return true;
    }
    return false;
}

inline LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message != CheckOrder) return DefWindowProcW(window, message, w, l);
    checkPending = false;
    for (HWND glow : windows) {
        if (TaskbarAbove(glow))
            SetWindowPos(glow, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    return 0;
}

inline void CALLBACK Reordered(HWINEVENTHOOK hook, DWORD, HWND parent, LONG object, LONG, DWORD, DWORD) {
    // Ignore child-control changes and coalesce desktop reorder bursts.
    if (hook == reorderHook && object == OBJID_CLIENT && parent == GetDesktopWindow() &&
        !checkPending && !windows.empty())
        checkPending = PostMessageW(windows.front(), CheckOrder, 0, 0) != FALSE;
}

// A soft halo with a brighter core at the bottom. UpdateLayeredWindow
// requires premultiplied BGRA, including zero colour at zero opacity.
constexpr DWORD GlowPixel(int row, int height) {
    const double t = static_cast<double>(row) / (height - 1);
    const double halo = t * t;
    const double core = halo * halo * halo * halo;
    const DWORD alpha = static_cast<DWORD>(110 * halo + 80 * core + 0.5);
    return (alpha << 24) | (alpha << 16) | ((alpha * 12 / 255) << 8) | (alpha * 30 / 255);
}

static_assert(GlowPixel(0, 56) == 0);
static_assert((GlowPixel(55, 56) >> 24) == 190);
static_assert([] {
    for (int y = 1; y < 56; ++y)
        if (GlowPixel(y, 56) < GlowPixel(y - 1, 56)) return false;
    return true;
}());

// Render once per display. Windows retains the pixels after the bitmap is freed.
inline bool Render(HWND window, const RECT& screen) {
    const int width = screen.right - screen.left;
    const int height = (std::min)(static_cast<int>(screen.bottom - screen.top),
                                  MulDiv(56, GetDpiForWindow(window), 96));
    if (width <= 0 || height < 2) return false;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    bool ok = false;
    if (bitmap) {
        auto row = static_cast<DWORD*>(pixels);
        for (int y = 0; y < height; ++y, row += width)
            std::fill_n(row, width, GlowPixel(y, height));

        HGDIOBJ previous = SelectObject(dc, bitmap);
        if (previous) {
            POINT origin{screen.left, screen.bottom - height}, source{};
            SIZE size{width, height};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            ok = UpdateLayeredWindow(window, nullptr, &origin, &size, dc, &source, 0, &blend, ULW_ALPHA);
            SelectObject(dc, previous);
        }
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    return ok;
}

inline BOOL CALLBACK AddMonitor(HMONITOR, HDC, LPRECT screen, LPARAM module) {
    // Create on the target monitor before measuring its DPI.
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                                  WS_EX_TRANSPARENT | WS_EX_TOPMOST, ClassName, nullptr, WS_POPUP,
                                  screen->left, screen->bottom - 1, screen->right - screen->left, 1,
                                  nullptr, nullptr, reinterpret_cast<HINSTANCE>(module), nullptr);
    if (!window) return FALSE;
    windows.push_back(window);
    if (!Render(window, *screen)) return FALSE;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return TRUE;
}

inline void Hide() {
    if (reorderHook) UnhookWinEvent(reorderHook);
    reorderHook = nullptr;
    checkPending = false;
    for (HWND window : windows) DestroyWindow(window);
    windows.clear();
}

inline bool Update(HINSTANCE module, bool visible, bool rebuild = false) {
    if (!visible || rebuild) Hide();
    if (!visible || !windows.empty()) return true;
    WNDCLASSW cls{};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = module;
    cls.lpszClassName = ClassName;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    if (EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(module))
        && !windows.empty()) {
        // Best effort. Keep the visible glow even if notifications are unavailable.
        reorderHook = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr,
            Reordered, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        return true;
    }
    Hide();
    return false;
}
}
