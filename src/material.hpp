#pragma once

#include <windows.h>

namespace qp {

struct Palette {
    COLORREF surface, text, muted, border, hover, accent, panel;
    COLORREF selected_text, selected_fill, tree;
    bool dark, high_contrast;
};

constexpr COLORREF hex(unsigned value) {
    return RGB((value >> 16) & 255, (value >> 8) & 255, value & 255);
}

Palette quiet_palette(bool dark, bool high_contrast, unsigned accent);
COLORREF blend(COLORREF first, COLORREF second, unsigned percent);
void gloss(HDC dc, RECT bounds, int diameter, COLORREF base, COLORREF border, const Palette& palette);
void theme_frame(HWND window, const Palette& palette);

} // namespace qp
