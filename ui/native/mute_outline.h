#pragma once

#include <windows.h>
#include <vector>

namespace MuteOutline {
inline std::vector<HWND> edges;
constexpr wchar_t ClassName[] = L"AudioBalanceLock.MuteOutline";

inline LRESULT CALLBACK Paint(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        SetDCBrushColor(dc, RGB(255, 32, 48));
        FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

// Thin strips avoid allocating a desktop-sized layered bitmap per display.
inline BOOL CALLBACK AddMonitor(HMONITOR, HDC, LPRECT screen, LPARAM module) {
    constexpr int width = 3;
    const auto [x, y, right, bottom] = *screen;
    const RECT strips[] = {
        {x, y, right, y + width}, {x, bottom - width, right, bottom},
        {x, y + width, x + width, bottom - width}, {right - width, y + width, right, bottom - width}
    };
    for (const auto& strip : strips) {
        HWND edge = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                                    WS_EX_TRANSPARENT | WS_EX_TOPMOST, ClassName, nullptr, WS_POPUP,
                                    strip.left, strip.top, strip.right - strip.left, strip.bottom - strip.top,
                                    nullptr, nullptr, reinterpret_cast<HINSTANCE>(module), nullptr);
        if (!edge) return FALSE;
        edges.push_back(edge);
        if (!SetLayeredWindowAttributes(edge, 0, 255, LWA_ALPHA)) return FALSE;
        ShowWindow(edge, SW_SHOWNOACTIVATE);
    }
    return TRUE;
}

inline void Hide() {
    for (HWND edge : edges) DestroyWindow(edge);
    edges.clear();
}

inline bool Update(HINSTANCE module, bool visible, bool rebuild = false) {
    if (!visible || rebuild) Hide();
    if (!visible || !edges.empty()) return true;
    WNDCLASSW cls{};
    cls.lpfnWndProc = Paint;
    cls.hInstance = module;
    cls.lpszClassName = ClassName;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    if (EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(module))
        && !edges.empty()) return true;
    Hide();
    return false;
}
}
