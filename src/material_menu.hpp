#pragma once

#include "material.hpp"

#include <array>

namespace qp {

UINT open_menu(HWND owner, HMENU menu, POINT anchor, const Palette& palette, const wchar_t* name,
               bool align_right = false, const std::array<COLORREF, 4>* accent_swatches = nullptr);

} // namespace qp
