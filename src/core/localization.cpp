#include "everytwins/localization.h"

#include <string>
#include <string_view>
#include <vector>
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
    const std::wstring_view tmpl(Text(id));
    const std::vector<std::wstring_view> args(arguments.begin(), arguments.end());

    std::wstring result;
    result.reserve(tmpl.size());

    std::size_t pos = 0U;
    while (pos < tmpl.size()) {
        const std::size_t open = tmpl.find(L'{', pos);
        if (open == std::wstring_view::npos) {
            result.append(tmpl.substr(pos));
            break;
        }
        result.append(tmpl.substr(pos, open - pos));

        const std::size_t close = tmpl.find(L'}', open + 1U);
        if (close == std::wstring_view::npos) {
            result.append(tmpl.substr(open));
            break;
        }

        const std::wstring_view index_span = tmpl.substr(open + 1U, close - open - 1U);
        std::size_t arg_index = 0U;
        bool valid_index = !index_span.empty();
        for (const wchar_t ch : index_span) {
            if (ch < L'0' || ch > L'9') {
                valid_index = false;
                break;
            }
            arg_index = arg_index * 10U + static_cast<std::size_t>(ch - L'0');
        }

        if (valid_index && arg_index < args.size()) {
            result.append(args[arg_index]);
            pos = close + 1U;
        } else {
            result.push_back(L'{');
            pos = open + 1U;
        }
    }
    return result;
}

} // namespace everytwins
