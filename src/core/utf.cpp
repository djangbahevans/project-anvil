#include "anvil/core/utf.hpp"

#include <format>
#include <optional>

namespace anvil::core {
namespace {

struct Decoded {
    char32_t code_point;
    std::size_t length;
};

std::optional<Decoded> decode(std::string_view s, std::size_t i) {
    const auto lead = static_cast<unsigned char>(s[i]);
    if (lead < 0x80) {
        return Decoded{lead, 1};
    }

    std::size_t length = 0;
    char32_t code_point = 0;
    char32_t minimum = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        code_point = lead & 0x1Fu;
        minimum = 0x80;
    } else if ((lead & 0xF0u) == 0xE0u) {
        length = 3;
        code_point = lead & 0x0Fu;
        minimum = 0x800;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        code_point = lead & 0x07u;
        minimum = 0x10000;
    } else {
        return std::nullopt;
    }

    if (s.size() - i < length) {
        return std::nullopt;
    }
    for (std::size_t k = 1; k < length; ++k) {
        const auto continuation = static_cast<unsigned char>(s[i + k]);
        if ((continuation & 0xC0u) != 0x80u) {
            return std::nullopt;
        }
        code_point = (code_point << 6) | (continuation & 0x3Fu);
    }

    const bool surrogate = code_point >= 0xD800 && code_point <= 0xDFFF;
    if (code_point < minimum || code_point > 0x10FFFF || surrogate) {
        return std::nullopt;
    }
    return Decoded{code_point, length};
}

} // namespace

std::expected<std::size_t, Error> utf16_length(std::string_view utf8) {
    std::size_t units = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto decoded = decode(utf8, i);
        if (!decoded) {
            return std::unexpected(Error{
                ErrorCode::invalid_encoding,
                std::format("invalid UTF-8 sequence at byte {}", i),
            });
        }
        units += decoded->code_point >= 0x10000 ? 2 : 1;
        i += decoded->length;
    }
    return units;
}

std::optional<std::size_t> find_invalid_utf8(std::string_view utf8) {
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto decoded = decode(utf8, i);
        if (!decoded) {
            return i;
        }
        i += decoded->length;
    }
    return std::nullopt;
}

std::u16string to_utf16(std::string_view utf8) {
    static constexpr char32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    std::u16string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 1;
        char32_t code_point = lead;
        if (lead >= 0x80) {
            if ((lead & 0xE0) == 0xC0) {
                length = 2;
                code_point = lead & 0x1Fu;
            } else if ((lead & 0xF0) == 0xE0) {
                length = 3;
                code_point = lead & 0x0Fu;
            } else if ((lead & 0xF8) == 0xF0) {
                length = 4;
                code_point = lead & 0x07u;
            } else {
                length = 0;
            }
        }
        bool valid = length != 0 && i + length <= utf8.size();
        for (std::size_t k = 1; valid && k < length; ++k) {
            const auto next = static_cast<unsigned char>(utf8[i + k]);
            valid = (next & 0xC0) == 0x80;
            code_point = (code_point << 6) | (next & 0x3Fu);
        }
        valid = valid && code_point >= minimum[length] && code_point <= 0x10FFFF &&
                (code_point < 0xD800 || code_point > 0xDFFF);
        if (!valid) {
            out.push_back(u'�');
            ++i;
            continue;
        }
        if (code_point >= 0x10000) {
            code_point -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (code_point >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (code_point & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(code_point));
        }
        i += length;
    }
    return out;
}

} // namespace anvil::core
