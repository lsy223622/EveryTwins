#include "everytwins/localization.h"

#include <string>

namespace everytwins {
namespace {

[[nodiscard]] std::wstring Placeholder(const std::size_t index) {
    return L"{" + std::to_wstring(index) + L"}";
}

} // namespace

const wchar_t* Text(const TextId id) noexcept {
    return SimplifiedChineseText(id);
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
