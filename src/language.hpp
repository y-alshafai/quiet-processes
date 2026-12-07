#pragma once

#include <string_view>

namespace qp {

enum class Language : unsigned { English, French, Arabic };

Language language();
void set_language(Language value);
const wchar_t* tr(const wchar_t* english);
const wchar_t* locale_name();
bool reads_right_to_left(std::wstring_view text);

} // namespace qp
