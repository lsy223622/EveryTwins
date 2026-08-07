#include "everytwins/localization.h"

#include <string>
#include <windows.h>

namespace everytwins {
namespace {

enum class TextLanguage {
    English,
    SimplifiedChinese,
};

[[nodiscard]] TextLanguage DetectTextLanguage() noexcept {
    // Use the user's Windows UI language rather than the locale used for
    // number/date formatting. The catalog currently supports Simplified
    // Chinese and English; all other UI languages use English.
    const LANGID language = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(language) == LANG_CHINESE) {
        return TextLanguage::SimplifiedChinese;
    }
    return TextLanguage::English;
}

[[nodiscard]] std::wstring Placeholder(const std::size_t index) {
    return L"{" + std::to_wstring(index) + L"}";
}

} // namespace

const wchar_t* Text(const TextId id) noexcept {
    static const TextLanguage language = DetectTextLanguage();
    if (language == TextLanguage::SimplifiedChinese) {
        return SimplifiedChineseText(id);
    }
    return EnglishText(id);
}

std::wstring FormatText(
    const TextId id,
    const std::initializer_list<std::wstring_view> arguments) {
    std::wstring result(Text(id));
    std::size_t index = 0U;
    for (const std::wstring_view argument : arguments) {
        const std::wstring placeholder = Placeholder(index++);
        std::size_t position = 0U;
        while ((position = result.find(placeholder, position)) != std::wstring::npos) {
            result.replace(position, placeholder.size(), argument);
            position += argument.size();
        }
    }
    return result;
}

} // namespace everytwins
