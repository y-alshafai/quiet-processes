#include "language.hpp"

#include <algorithm>
#include <atomic>
#include <iterator>

namespace qp {
namespace {

struct Translation {
    std::wstring_view english;
    const wchar_t* french;
    const wchar_t* arabic;
};

constexpr Translation catalog[]{
#include "translations.inc"
};

static_assert(std::ranges::is_sorted(catalog, {}, &Translation::english));

std::atomic<Language> active_language{Language::English};

} // namespace

Language language() { return active_language.load(std::memory_order_relaxed); }

void set_language(Language value) { active_language.store(value, std::memory_order_relaxed); }

const wchar_t* locale_name() {
    switch (language()) {
    case Language::French: return L"fr-FR";
    case Language::Arabic: return L"ar-SA";
    default: return nullptr;
    }
}

const wchar_t* tr(const wchar_t* english) {
    const auto selected = language();
    if (selected == Language::English)
        return english;
    const std::wstring_view key(english);
    const auto found = std::ranges::lower_bound(catalog, key, {}, &Translation::english);
    if (found == std::end(catalog) || found->english != key)
        return english;
    return selected == Language::French ? found->french : found->arabic;
}

bool reads_right_to_left(std::wstring_view text) {
    if (language() != Language::Arabic)
        return false;
    return std::ranges::any_of(text, [](wchar_t ch) { return ch >= 0x0600 && ch <= 0x06ff; });
}

} // namespace qp
