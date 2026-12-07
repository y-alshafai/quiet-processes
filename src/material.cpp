#include "material.hpp"

#include <dwmapi.h>
#include <array>

namespace qp {

Palette quiet_palette(bool dark, bool high_contrast, unsigned accent) {
    if (high_contrast)
        return {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWTEXT),
                GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_BTNFACE), GetSysColor(COLOR_WINDOWTEXT),
                GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_HIGHLIGHTTEXT), GetSysColor(COLOR_HIGHLIGHT),
                GetSysColor(COLOR_WINDOWTEXT), false, true};
    constexpr std::array light_accents{0x2E754D, 0x285AAB, 0x6945A6, 0x88540F};
    constexpr std::array dark_accents{0x79C998, 0x92B8FF, 0xC5ACFB, 0xF1BD75};
    constexpr std::array light_fills{0xE9EEF9, 0xE3EDFF, 0xF0E9FC, 0xFCEDD7};
    constexpr std::array dark_fills{0x363F53, 0x283D60, 0x413453, 0x4A3B29};
    const auto ink = hex((dark ? dark_accents : light_accents)[accent]);
    const auto wash = hex((dark ? dark_fills : light_fills)[accent]);
    if (dark)
        return {hex(0x22262F), hex(0xF2F4FA), hex(0xB5BDCE), hex(0x424957), wash, ink,
                hex(0x1F252D), hex(0xF2F4FA), wash, hex(0xA9CBFF), true, false};
    return {hex(0xFAFBFF), hex(0x202634), hex(0x4E586C), hex(0xD9DFEA), wash, ink,
            hex(0xFFFFFF), hex(0x202634), wash, hex(0x2457A0), false, false};
}

COLORREF blend(COLORREF first, COLORREF second, unsigned percent) {
    const auto channel = [percent](unsigned a, unsigned b) {
        return (a * (100 - percent) + b * percent + 50) / 100;
    };
    return RGB(channel(GetRValue(first), GetRValue(second)), channel(GetGValue(first), GetGValue(second)),
               channel(GetBValue(first), GetBValue(second)));
}

void gloss(HDC dc, RECT bounds, int diameter, COLORREF base, COLORREF border, const Palette& palette) {
    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
        return;
    const int saved = SaveDC(dc);
    if (!saved)
        return;
    if (diameter > 0) {
        const auto shape = CreateRoundRectRgn(bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
        if (shape) {
            ExtSelectClipRgn(dc, shape, RGN_AND);
            DeleteObject(shape);
        }
    }
    const COLORREF light = palette.high_contrast ? base : blend(base, RGB(255,255,255), palette.dark ? 8 : 66);
    const COLORREF depth = palette.high_contrast ? base : blend(base, palette.dark ? hex(0x171C27) : hex(0xE6EDF8), 23);
    const auto vertex = [](LONG x, LONG y, COLORREF rgb) {
        const auto value = [](unsigned byte) { return static_cast<COLOR16>(byte * 257); };
        return TRIVERTEX{x, y, value(GetRValue(rgb)), value(GetGValue(rgb)), value(GetBValue(rgb)), 0};
    };
    TRIVERTEX stops[]{vertex(bounds.left, bounds.top, light), vertex(bounds.right, bounds.bottom, depth)};
    GRADIENT_RECT region{0, 1};
    if (light == depth || !GradientFill(dc, stops, 2, &region, 1, GRADIENT_FILL_RECT_V)) {
        SetDCBrushColor(dc, base);
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    RestoreDC(dc, saved);
    if (diameter > 0) {
        const auto brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, border);
        RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
        SelectObject(dc, pen);
        SelectObject(dc, brush);
    }
}

void theme_frame(HWND window, const Palette& palette) {
    const BOOL dark = palette.dark;
    const auto corners = DWMWCP_ROUND;
    const COLORREF caption = palette.high_contrast ? DWMWA_COLOR_DEFAULT : palette.surface;
    const COLORREF text = palette.high_contrast ? DWMWA_COLOR_DEFAULT : palette.text;
    const COLORREF border = palette.high_contrast ? DWMWA_COLOR_DEFAULT : palette.border;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &text, sizeof(text));
    DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

} // namespace qp
