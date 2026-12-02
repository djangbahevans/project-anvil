#include "anvil/core/file_name_order.hpp"

#include "collation_table.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace anvil::core {

namespace {

// Secondary weights, in the order of the root collation; zero is no accent.
namespace Accent {
inline constexpr std::uint8_t none = 0;
inline constexpr std::uint8_t acute = 1;
inline constexpr std::uint8_t grave = 2;
inline constexpr std::uint8_t circumflex = 3;
inline constexpr std::uint8_t ring = 4;
inline constexpr std::uint8_t diaeresis = 5;
inline constexpr std::uint8_t tilde = 6;
inline constexpr std::uint8_t cedilla = 7;
inline constexpr std::uint8_t stroke = 8;
inline constexpr std::uint8_t ligature = 9;
} // namespace Accent

const collation::Symbol* find_symbol(char32_t c) {
    const auto found =
        std::ranges::lower_bound(collation::symbols, c, {}, &collation::Symbol::code_point);
    return found != collation::symbols.end() && found->code_point == c ? &*found : nullptr;
}

struct Decomposition {
    char32_t character;
    char base;
    std::uint8_t accent;
};

constexpr std::array decompositions = std::to_array<Decomposition>({
    {U'À', 'a', Accent::grave},      {U'Á', 'a', Accent::acute},
    {U'Â', 'a', Accent::circumflex}, {U'Ã', 'a', Accent::tilde},
    {U'Ä', 'a', Accent::diaeresis},  {U'Å', 'a', Accent::ring},
    {U'Ç', 'c', Accent::cedilla},    {U'È', 'e', Accent::grave},
    {U'É', 'e', Accent::acute},      {U'Ê', 'e', Accent::circumflex},
    {U'Ë', 'e', Accent::diaeresis},  {U'Ì', 'i', Accent::grave},
    {U'Í', 'i', Accent::acute},      {U'Î', 'i', Accent::circumflex},
    {U'Ï', 'i', Accent::diaeresis},  {U'Ñ', 'n', Accent::tilde},
    {U'Ò', 'o', Accent::grave},      {U'Ó', 'o', Accent::acute},
    {U'Ô', 'o', Accent::circumflex}, {U'Õ', 'o', Accent::tilde},
    {U'Ö', 'o', Accent::diaeresis},  {U'Ø', 'o', Accent::stroke},
    {U'Ù', 'u', Accent::grave},      {U'Ú', 'u', Accent::acute},
    {U'Û', 'u', Accent::circumflex}, {U'Ü', 'u', Accent::diaeresis},
    {U'Ý', 'y', Accent::acute},      {U'à', 'a', Accent::grave},
    {U'á', 'a', Accent::acute},      {U'â', 'a', Accent::circumflex},
    {U'ã', 'a', Accent::tilde},      {U'ä', 'a', Accent::diaeresis},
    {U'å', 'a', Accent::ring},       {U'ç', 'c', Accent::cedilla},
    {U'è', 'e', Accent::grave},      {U'é', 'e', Accent::acute},
    {U'ê', 'e', Accent::circumflex}, {U'ë', 'e', Accent::diaeresis},
    {U'ì', 'i', Accent::grave},      {U'í', 'i', Accent::acute},
    {U'î', 'i', Accent::circumflex}, {U'ï', 'i', Accent::diaeresis},
    {U'ñ', 'n', Accent::tilde},      {U'ò', 'o', Accent::grave},
    {U'ó', 'o', Accent::acute},      {U'ô', 'o', Accent::circumflex},
    {U'õ', 'o', Accent::tilde},      {U'ö', 'o', Accent::diaeresis},
    {U'ø', 'o', Accent::stroke},     {U'ù', 'u', Accent::grave},
    {U'ú', 'u', Accent::acute},      {U'û', 'u', Accent::circumflex},
    {U'ü', 'u', Accent::diaeresis},  {U'ý', 'y', Accent::acute},
    {U'ÿ', 'y', Accent::diaeresis},
});

constexpr char32_t invalid_byte_base = 0x110000;

std::vector<char32_t> decode(std::string_view text) {
    std::vector<char32_t> out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        char32_t code = 0;
        if (lead < 0x80) {
            length = 1;
            code = lead;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1Fu;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0Fu;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code = lead & 0x07u;
        }
        bool valid = length != 0 && i + length <= text.size();
        for (std::size_t k = 1; valid && k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            valid = (next & 0xC0u) == 0x80u;
            code = (code << 6) | (next & 0x3Fu);
        }
        constexpr std::array<char32_t, 5> smallest = {0, 0, 0x80, 0x800, 0x10000};
        valid = valid && code >= smallest[length] && code <= 0x10FFFF &&
                !(code >= 0xD800 && code <= 0xDFFF);
        if (valid) {
            out.push_back(code);
            i += length;
        } else {
            out.push_back(invalid_byte_base + static_cast<unsigned char>(text[i]));
            ++i;
        }
    }
    return out;
}

bool is_ascii_digit(char32_t c) {
    return c >= U'0' && c <= U'9';
}

bool is_ignorable(char32_t c) {
    return c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) ||
           std::ranges::binary_search(collation::ignorable, c);
}

// The lower case of a Greek or Cyrillic capital and whether `c` was one; other characters are
// returned as they are.
std::pair<char32_t, bool> fold_case(char32_t c) {
    const bool greek = c >= 0x391 && c <= 0x3A9 && c != 0x3A2;
    const bool cyrillic = c >= 0x410 && c <= 0x42F;
    const bool cyrillic_extended = c >= 0x400 && c <= 0x40F;
    if (greek || cyrillic) {
        return {c + 0x20, true};
    }
    if (cyrillic_extended) {
        return {c + 0x50, true};
    }
    return {c, false};
}

std::size_t utf16_length_of(const std::vector<char32_t>& characters) {
    std::size_t length = 0;
    for (const char32_t c : characters) {
        length += (c >= 0x10000 && c < invalid_byte_base) ? 2 : 1;
    }
    return length;
}

const collation::Expansion* find_expansion(char32_t c) {
    if (c < 0xA0) {
        return nullptr;
    }
    const auto found =
        std::ranges::lower_bound(collation::expansions, c, {}, &collation::Expansion::code_point);
    return found != collation::expansions.end() && found->code_point == c ? &*found : nullptr;
}

} // namespace

FileNameKey::FileNameKey(std::string_view name, bool text) : bytes_(name) {
    std::vector<char32_t> characters = decode(name);
    utf16_length_ = utf16_length_of(characters);

    // The characters that the collator reads as sequences are replaced by them, so that the digits
    // among them join those beside them. Both vectors are empty when no character is replaced.
    std::vector<std::uint8_t> variants;
    std::vector<bool> expanded;
    if (std::ranges::any_of(characters, [](char32_t c) { return find_expansion(c) != nullptr; })) {
        std::vector<char32_t> flat;
        flat.reserve(characters.size());
        for (const char32_t c : characters) {
            if (const collation::Expansion* expansion = find_expansion(c)) {
                for (std::size_t k = 0; k < expansion->length; ++k) {
                    flat.push_back(collation::expansion_text[expansion->first + k]);
                    variants.push_back(expansion->variant);
                    expanded.push_back(true);
                }
            } else {
                flat.push_back(c);
                variants.push_back(0);
                expanded.push_back(false);
            }
        }
        characters = std::move(flat);
    }
    const auto variant_at = [&variants](std::size_t i) {
        return variants.empty() ? std::uint8_t{0} : variants[i];
    };
    const auto expanded_at = [&expanded](std::size_t i) {
        return !expanded.empty() && expanded[i];
    };
    elements_.reserve(characters.size());

    const auto push_letter = [this](char base, std::uint8_t accent, std::uint8_t tertiary) {
        elements_.push_back(Element{.kind = Kind::letter,
                                    .value = static_cast<std::uint32_t>(base - 'a'),
                                    .digits = {},
                                    .accent = accent,
                                    .tertiary = tertiary});
    };
    const auto push_other = [this](Kind kind, std::uint32_t value, std::uint8_t accent = 0,
                                   std::uint8_t tertiary = 0) {
        elements_.push_back(Element{
            .kind = kind, .value = value, .digits = {}, .accent = accent, .tertiary = tertiary});
    };

    // In text, the blanks below the space come before it, and every punctuation after them.
    constexpr std::u32string_view text_blanks = U"\t\v\f";
    const std::uint32_t punctuation_base =
        text ? static_cast<std::uint32_t>(text_blanks.size()) : 0;

    // The third weight of a letter: the case, or what the collator gives the variant it came from.
    const auto above = [&](std::size_t i, bool upper) {
        return expanded_at(i) ? variant_at(i) : static_cast<std::uint8_t>(upper ? 1 : 0);
    };

    for (std::size_t i = 0; i < characters.size();) {
        const char32_t c = characters[i];
        if (const std::size_t blank = text_blanks.find(c);
            text && blank != std::u32string_view::npos) {
            push_other(Kind::punctuation, static_cast<std::uint32_t>(blank));
            ++i;
        } else if (is_ignorable(c)) {
            ++i;
        } else if (is_ascii_digit(c) && expanded_at(i) && !text) {
            push_other(Kind::expanded_digit, static_cast<std::uint32_t>(c - U'0'), 0,
                       variant_at(i));
            ++i;
        } else if (is_ascii_digit(c)) {
            std::size_t end = text ? i + 1 : i;
            while (!text && end < characters.size() && is_ascii_digit(characters[end]) &&
                   !expanded_at(end)) {
                ++end;
            }
            std::size_t first = i;
            while (first + 1 < end && characters[first] == U'0') {
                ++first;
            }
            Element number;
            number.kind = Kind::digits;
            number.tertiary = variant_at(i);
            for (std::size_t k = first; k < end; ++k) {
                number.digits.push_back(static_cast<char>(characters[k]));
            }
            elements_.push_back(std::move(number));
            i = end;
        } else if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z')) {
            push_letter(static_cast<char>(c | 0x20), Accent::none,
                        c <= U'Z' && !expanded_at(i) ? collation::upper_letters[c - U'A']
                                                     : above(i, false));
            ++i;
        } else if (c == U'æ' || c == U'Æ') {
            push_letter('a', Accent::ligature, above(i, c == U'Æ'));
            push_letter('e', Accent::ligature, above(i, c == U'Æ'));
            ++i;
        } else if (c == U'ß') {
            push_letter('s', Accent::ligature, above(i, false));
            push_letter('s', Accent::ligature, above(i, false));
            ++i;
        } else if (const auto found =
                       std::ranges::find(decompositions, c, &Decomposition::character);
                   found != decompositions.end()) {
            push_letter(found->base, found->accent, above(i, c < U'ß'));
            ++i;
        } else if (const collation::Symbol* symbol = find_symbol(c)) {
            push_other(Kind::punctuation, punctuation_base + symbol->primary, symbol->secondary,
                       static_cast<std::uint8_t>(symbol->tertiary + variant_at(i)));
            ++i;
        } else {
            const auto [lower, upper] = fold_case(c);
            elements_.push_back(Element{.kind = Kind::other,
                                        .value = static_cast<std::uint32_t>(lower),
                                        .digits = {},
                                        .accent = Accent::none,
                                        .tertiary = above(i, upper)});
            ++i;
        }
    }
}

std::strong_ordering FileNameKey::operator<=>(const FileNameKey& other) const {
    const std::size_t shared = std::min(elements_.size(), other.elements_.size());
    for (std::size_t i = 0; i < shared; ++i) {
        const Element& a = elements_[i];
        const Element& b = other.elements_[i];
        if (a.kind != b.kind) {
            return a.kind <=> b.kind;
        }
        if (a.kind == Kind::digits) {
            if (a.digits.size() != b.digits.size()) {
                return a.digits.size() <=> b.digits.size();
            }
            if (const auto order = a.digits.compare(b.digits) <=> 0; order != 0) {
                return order;
            }
        } else if (const auto order = a.value <=> b.value; order != 0) {
            return order;
        }
    }
    if (elements_.size() != other.elements_.size()) {
        return elements_.size() <=> other.elements_.size();
    }
    for (std::size_t i = 0; i < shared; ++i) {
        if (const auto order = elements_[i].accent <=> other.elements_[i].accent; order != 0) {
            return order;
        }
    }
    for (std::size_t i = 0; i < shared; ++i) {
        if (const auto order = elements_[i].tertiary <=> other.elements_[i].tertiary; order != 0) {
            return order;
        }
    }
    if (utf16_length_ != other.utf16_length_) {
        return utf16_length_ <=> other.utf16_length_;
    }
    return bytes_.compare(other.bytes_) <=> 0;
}

std::u32string text_sort_key(std::string_view text) {
    const FileNameKey key(text, true);
    // The levels one after the other, each ended by a zero, which is below every weight: letters
    // and so on first, then accents, then case.
    std::u32string result;
    result.reserve(3 * (key.elements_.size() + 1));
    for (const FileNameKey::Element& element : key.elements_) {
        const auto kind = static_cast<std::uint32_t>(element.kind) + 1;
        const auto value = element.kind == FileNameKey::Kind::digits
                               ? static_cast<std::uint32_t>(element.digits.front())
                               : element.value;
        result.push_back(static_cast<char32_t>(kind << 24 | value));
    }
    result.push_back(0);
    for (const FileNameKey::Element& element : key.elements_) {
        result.push_back(static_cast<char32_t>(element.accent + 1));
    }
    result.push_back(0);
    for (const FileNameKey::Element& element : key.elements_) {
        result.push_back(element.tertiary + 1);
    }
    return result;
}

std::strong_ordering compare_file_names(std::string_view a, std::string_view b) {
    return FileNameKey(a) <=> FileNameKey(b);
}

} // namespace anvil::core
