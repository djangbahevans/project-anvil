#include "anvil/ui/theme_store.hpp"

#include "anvil/core/jsonc.hpp"
#include "anvil/platform/file.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace anvil::ui {

ThemeStore::ThemeStore(WorkbenchColors& colors, const std::filesystem::path& directory,
                       std::shared_ptr<core::Logger> logger, QObject* parent)
    : QObject(parent), colors_(colors), logger_(std::move(logger)) {
    const auto text = platform::read_file(directory / "themes.json");
    if (!text) {
        logger_->log(core::LogLevel::error, "theme",
                     "The list of color themes cannot be read: " + text.error().message);
        return;
    }
    const auto list = core::parse_jsonc(*text);
    if (!list || !list->is_array()) {
        logger_->log(core::LogLevel::error, "theme",
                     "The list of color themes is not valid: " +
                         (list ? std::string("an array is expected") : list.error().message));
        return;
    }
    for (const nlohmann::json& item : *list) {
        if (!item.is_object() || !item.contains("path") || !item["path"].is_string() ||
            !(item.contains("id") || item.contains("label"))) {
            continue;
        }
        Entry entry;
        entry.label = item.value("label", std::string());
        entry.id = item.value("id", entry.label);
        entry.kind = core::theme_kind_from_ui_theme(item.value("uiTheme", std::string()));
        entry.file = directory / item["path"].get<std::string>();
        themes_.push_back(std::move(entry));
    }
}

void ThemeStore::add_themes(std::vector<Entry> themes) {
    for (Entry& entry : themes) {
        if (entry.id.empty()) {
            entry.id = entry.label;
        }
        if (std::ranges::any_of(themes_,
                                [&](const Entry& listed) { return listed.id == entry.id; })) {
            logger_->log(core::LogLevel::warning, "theme",
                         "The color theme '" + entry.id + "' from " + entry.file.string() +
                             " is left out because a theme of that name is listed already");
            continue;
        }
        std::error_code ignored;
        entry.available = std::filesystem::exists(entry.file, ignored);
        if (!entry.available) {
            logger_->log(core::LogLevel::warning, "theme",
                         "The color theme '" + entry.id +
                             "' is unavailable: " + entry.file.string() + " does not exist");
        }
        themes_.push_back(std::move(entry));
    }
}

const ThemeStore::Entry* ThemeStore::find(std::string_view name) const {
    for (const Entry& entry : themes_) {
        if (entry.id == name) {
            return &entry;
        }
    }
    for (const Entry& entry : themes_) {
        if (entry.label == name) {
            return &entry;
        }
    }
    return nullptr;
}

namespace {

QColor to_qcolor(const core::Rgba& color) {
    return QColor(color.red, color.green, color.blue, color.alpha);
}

// What the theme says about the key, or about the key it defaults to.
std::optional<core::Rgba> own_color(const core::ColorTheme& theme, const WorkbenchColorKey& key) {
    if (const auto color = theme.color(key.key)) {
        return color;
    }
    for (const WorkbenchColorKey& other : WorkbenchColors::known_keys()) {
        if (!key.fallback_key.empty() && other.key == key.fallback_key) {
            return own_color(theme, other);
        }
    }
    return std::nullopt;
}

bool is_high_contrast(core::ThemeKind kind) {
    return kind == core::ThemeKind::high_contrast_dark ||
           kind == core::ThemeKind::high_contrast_light;
}

// The theme's `contrastBorder`, which the registry gives to high contrast themes that set none.
std::optional<core::Rgba> contrast_border(const core::ColorTheme& theme, core::ThemeKind kind) {
    if (const auto color = theme.color("contrastBorder")) {
        return color;
    }
    if (kind == core::ThemeKind::high_contrast_dark) {
        return core::Rgba{0x6f, 0xc3, 0xdf, 0xff};
    }
    if (kind == core::ThemeKind::high_contrast_light) {
        return core::Rgba{0x0f, 0x4a, 0x85, 0xff};
    }
    return std::nullopt;
}

// The registry's slider of a scroll bar, which high contrast themes derive from their
// `contrastBorder`.
std::optional<core::Rgba> slider_default(std::string_view key, const core::ColorTheme& theme,
                                         core::ThemeKind kind) {
    const bool rest = key == "scrollbarSlider.background";
    const bool hover = key == "scrollbarSlider.hoverBackground";
    if (!rest && !hover && key != "scrollbarSlider.activeBackground") {
        return std::nullopt;
    }
    const bool light = kind == core::ThemeKind::light;
    if (is_high_contrast(kind)) {
        const bool light_contrast = kind == core::ThemeKind::high_contrast_light;
        core::Rgba color = *contrast_border(theme, kind);
        const double opacity = rest ? (light_contrast ? 0.4 : 0.6) : hover ? 0.8 : 1.0;
        color.alpha = static_cast<std::uint8_t>(std::lround(color.alpha * opacity));
        return color;
    }
    if (rest) {
        return light ? core::Rgba{0x64, 0x64, 0x64, 0x66} : core::Rgba{0x79, 0x79, 0x79, 0x66};
    }
    if (hover) {
        return core::Rgba{0x64, 0x64, 0x64, 0xb3};
    }
    return light ? core::Rgba{0x00, 0x00, 0x00, 0x99} : core::Rgba{0xbf, 0xbf, 0xbf, 0x66};
}

// The registry's colors of high contrast that stand in front of those of the default themes,
// which are made for other backgrounds.
std::optional<core::Rgba> high_contrast_default(std::string_view key, const core::ColorTheme& theme,
                                                core::ThemeKind kind) {
    if (!is_high_contrast(kind)) {
        return std::nullopt;
    }
    const bool dark = kind == core::ThemeKind::high_contrast_dark;
    const core::Rgba foreground = theme.color("foreground")
                                      .value_or(dark ? core::Rgba{0xff, 0xff, 0xff, 0xff}
                                                     : core::Rgba{0x29, 0x29, 0x29, 0xff});
    const core::Rgba focus = theme.color("focusBorder")
                                 .value_or(dark ? core::Rgba{0xf3, 0x85, 0x18, 0xff}
                                                : core::Rgba{0x00, 0x6b, 0xbd, 0xff});
    if (key == "foreground") {
        return foreground;
    }
    if (key == "focusBorder" || key == "toolbar.hoverOutline") {
        return focus;
    }
    if (key == "descriptionForeground") {
        core::Rgba color = foreground;
        color.alpha = static_cast<std::uint8_t>(std::lround(color.alpha * 0.7));
        return color;
    }
    if (key == "keybindingLabel.background") {
        return core::Rgba{0x00, 0x00, 0x00, 0x00};
    }
    if (key == "keybindingLabel.foreground") {
        return dark ? core::Rgba{0xff, 0xff, 0xff, 0xff} : foreground;
    }
    if (key == "keybindingLabel.border") {
        return dark ? core::Rgba{0x6f, 0xc3, 0xdf, 0xff} : *contrast_border(theme, kind);
    }
    if (key == "keybindingLabel.bottomBorder") {
        return dark ? core::Rgba{0x6f, 0xc3, 0xdf, 0xff} : foreground;
    }
    if (key == "editor.selectionBackground") {
        return dark ? core::Rgba{0xf3, 0xf5, 0x18, 0xff} : core::Rgba{0x0f, 0x4a, 0x85, 0xff};
    }
    return std::nullopt;
}

// The arithmetic of VS Code's `Color`, as far as `lessProminent` needs it, with its rounding, so
// that a derived color is the same to the last step.
namespace vscode_color {

double rounded(double value, int digits) {
    const double scale = std::pow(10.0, digits);
    return std::floor(value * scale + 0.5) / scale;
}

double luminance(const core::Rgba& color) {
    const auto component = [](std::uint8_t value) {
        const double c = value / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return rounded(0.2126 * component(color.red) + 0.7152 * component(color.green) +
                       0.0722 * component(color.blue),
                   4);
}

// `color` with its lightness changed by `change` times what it is.
core::Rgba shaded(const core::Rgba& color, double change) {
    const double r = color.red / 255.0;
    const double g = color.green / 255.0;
    const double b = color.blue / 255.0;
    const double highest = std::max({r, g, b});
    const double lowest = std::min({r, g, b});
    const double chroma = highest - lowest;
    double lightness = (lowest + highest) / 2;
    double hue = 0;
    double saturation = 0;
    if (chroma > 0) {
        saturation = std::min(
            lightness <= 0.5 ? chroma / (2 * lightness) : chroma / (2 - 2 * lightness), 1.0);
        if (highest == r) {
            hue = (g - b) / chroma + (g < b ? 6 : 0);
        } else if (highest == g) {
            hue = (b - r) / chroma + 2;
        } else {
            hue = (r - g) / chroma + 4;
        }
        hue = std::floor(hue * 60 + 0.5);
    }
    saturation = rounded(saturation, 3);
    lightness = rounded(lightness, 3);
    lightness = rounded(std::clamp(lightness + lightness * change, 0.0, 1.0), 3);

    double red = lightness;
    double green = lightness;
    double blue = lightness;
    if (saturation > 0) {
        const double q = lightness < 0.5 ? lightness * (1 + saturation)
                                         : lightness + saturation - lightness * saturation;
        const double p = 2 * lightness - q;
        const auto channel = [p, q](double t) {
            t += t < 0 ? 1 : t > 1 ? -1 : 0;
            if (t < 1.0 / 6) {
                return p + (q - p) * 6 * t;
            }
            if (t < 1.0 / 2) {
                return q;
            }
            return t < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - t) * 6 : p;
        };
        red = channel(hue / 360 + 1.0 / 3);
        green = channel(hue / 360);
        blue = channel(hue / 360 - 1.0 / 3);
    }
    const auto byte = [](double value) {
        return static_cast<std::uint8_t>(std::clamp(std::floor(value * 255 + 0.5), 0.0, 255.0));
    };
    return {byte(red), byte(green), byte(blue), color.alpha};
}

// The registry's `lessProminent`: the color moved toward the background, made translucent.
core::Rgba less_prominent(const core::Rgba& color, const core::Rgba& background, double factor,
                          double transparency) {
    const double from = luminance(color);
    const double behind = luminance(background);
    const double change = from < behind   ? factor * (behind - from) / behind
                          : from > behind ? -factor * (from - behind) / from
                                          : 0;
    core::Rgba result = shaded(color, change);
    const double alpha = rounded(rounded(color.alpha / 255.0, 3) * transparency, 3);
    result.alpha = static_cast<std::uint8_t>(std::lround(alpha * 255));
    return result;
}

} // namespace vscode_color

// The registry's colors of what the editor marks around carets and selections.
std::optional<core::Rgba> highlight_default(std::string_view key, const core::ColorTheme& theme,
                                            core::ThemeKind kind) {
    const bool light = kind == core::ThemeKind::light;
    if (key == "editorBracketMatch.background") {
        return kind == core::ThemeKind::high_contrast_light ? core::Rgba{0x00, 0x00, 0x00, 0x00}
                                                            : core::Rgba{0x00, 0x64, 0x00, 0x1a};
    }
    if (key == "editorBracketMatch.border") {
        if (is_high_contrast(kind)) {
            return contrast_border(theme, kind);
        }
        return light ? core::Rgba{0xb9, 0xb9, 0xb9, 0xff} : core::Rgba{0x88, 0x88, 0x88, 0xff};
    }
    if (key == "editor.findRangeHighlightBackground") {
        if (is_high_contrast(kind)) {
            return std::nullopt;
        }
        return light ? core::Rgba{0xb4, 0xb4, 0xb4, 0x4d} : core::Rgba{0x3a, 0x3d, 0x41, 0x66};
    }
    if (key == "editor.findRangeHighlightBorder") {
        // `contrastActiveBorder` at two fifths of its strength; other themes have no border.
        auto border = high_contrast_default("focusBorder", theme, kind);
        if (border) {
            border->alpha = static_cast<std::uint8_t>(std::lround(border->alpha * 0.4));
        }
        return border;
    }
    if (key == "editor.snippetTabstopHighlightBackground") {
        return light || kind == core::ThemeKind::high_contrast_light
                   ? core::Rgba{0x0a, 0x32, 0x64, 0x33}
                   : core::Rgba{0x7c, 0x7c, 0x7c, 0x4d};
    }
    if (key == "editor.snippetFinalTabstopHighlightBorder") {
        if (kind == core::ThemeKind::high_contrast_light) {
            return core::Rgba{0x29, 0x29, 0x29, 0xff};
        }
        return light ? core::Rgba{0x0a, 0x32, 0x64, 0x80} : core::Rgba{0x52, 0x52, 0x52, 0xff};
    }
    const bool selection_border = key == "editor.selectionHighlightBorder";
    const bool word_border =
        key == "editor.wordHighlightBorder" || key == "editor.wordHighlightTextBorder";
    if (is_high_contrast(kind)) {
        // `contrastActiveBorder`, which is the theme's `focusBorder`.
        if (selection_border || word_border) {
            return high_contrast_default("focusBorder", theme, kind);
        }
        return std::nullopt;
    }
    if (key == "editor.selectionHighlightBackground") {
        const core::Rgba selection = theme.color("editor.selectionBackground")
                                         .value_or(light ? core::Rgba{0xad, 0xd6, 0xff, 0xff}
                                                         : core::Rgba{0x26, 0x4f, 0x78, 0xff});
        const core::Rgba background = theme.color("editor.background")
                                          .value_or(light ? core::Rgba{0xff, 0xff, 0xff, 0xff}
                                                          : core::Rgba{0x1e, 0x1e, 0x1e, 0xff});
        return vscode_color::less_prominent(selection, background, 0.3, 0.6);
    }
    if (key == "editor.wordHighlightBackground" || key == "editor.wordHighlightTextBackground") {
        return light ? core::Rgba{0x57, 0x57, 0x57, 0x40} : core::Rgba{0x57, 0x57, 0x57, 0xb8};
    }
    return std::nullopt;
}

// The registry's colors of what the editor marks diagnostics with.
std::optional<core::Rgba> diagnostic_default(std::string_view key, const core::ColorTheme& theme,
                                             core::ThemeKind kind) {
    const bool light = kind == core::ThemeKind::light;
    const bool dark_contrast = kind == core::ThemeKind::high_contrast_dark;
    const bool light_contrast = kind == core::ThemeKind::high_contrast_light;
    const auto by_kind = [&](core::Rgba dark, core::Rgba on_light, core::Rgba on_dark_contrast,
                             core::Rgba on_light_contrast) {
        return light            ? on_light
               : dark_contrast  ? on_dark_contrast
               : light_contrast ? on_light_contrast
                                : dark;
    };
    if (key == "badge.background") {
        return by_kind({0x4d, 0x4d, 0x4d, 0xff}, {0xc4, 0xc4, 0xc4, 0xff}, {0x00, 0x00, 0x00, 0xff},
                       {0x0f, 0x4a, 0x85, 0xff});
    }
    if (key == "badge.foreground") {
        return by_kind({0xff, 0xff, 0xff, 0xff}, {0x33, 0x33, 0x33, 0xff}, {0xff, 0xff, 0xff, 0xff},
                       {0xff, 0xff, 0xff, 0xff});
    }
    if (key == "editorError.foreground") {
        return by_kind({0xf1, 0x4c, 0x4c, 0xff}, {0xe5, 0x14, 0x00, 0xff}, {0xf4, 0x87, 0x71, 0xff},
                       {0xb5, 0x20, 0x0d, 0xff});
    }
    if (key == "editorWarning.foreground") {
        return by_kind({0xcc, 0xa7, 0x00, 0xff}, {0xbf, 0x88, 0x03, 0xff}, {0xff, 0xd3, 0x70, 0xff},
                       {0x89, 0x55, 0x03, 0xff});
    }
    if (key == "editorInfo.foreground") {
        return by_kind({0x59, 0xa4, 0xf9, 0xff}, {0x00, 0x63, 0xd3, 0xff}, {0x59, 0xa4, 0xf9, 0xff},
                       {0x00, 0x63, 0xd3, 0xff});
    }
    if (key == "editorLink.activeForeground") {
        return by_kind({0x4e, 0x94, 0xce, 0xff}, {0x00, 0x00, 0xff, 0xff}, {0x00, 0xff, 0xff, 0xff},
                       {0x29, 0x29, 0x29, 0xff});
    }
    if (key == "editorHint.foreground" && !is_high_contrast(kind)) {
        return light ? core::Rgba{0x6c, 0x6c, 0x6c, 0xff} : core::Rgba{0xee, 0xee, 0xee, 0xb3};
    }
    if (key == "editorUnnecessaryCode.opacity" && !is_high_contrast(kind)) {
        return light ? core::Rgba{0x00, 0x00, 0x00, 0x77} : core::Rgba{0x00, 0x00, 0x00, 0xaa};
    }
    if (key == "editorUnnecessaryCode.border" && is_high_contrast(kind)) {
        return dark_contrast ? std::optional(core::Rgba{0xff, 0xff, 0xff, 0xcc})
                             : contrast_border(theme, kind);
    }
    return std::nullopt;
}

// The registry's colors of the icons of symbols: most follow the foreground, and the kinds that
// have a color of their own have the same on dark and on light themes, and in high contrast.
std::optional<core::Rgba> symbol_icon_default(std::string_view key, core::ThemeKind kind) {
    struct Own {
        std::string_view key;
        core::Rgba dark;
        core::Rgba light;
    };
    constexpr core::Rgba orange_dark{0xee, 0x9d, 0x28, 0xff};
    constexpr core::Rgba orange_light{0xd6, 0x7e, 0x00, 0xff};
    constexpr core::Rgba purple_dark{0xb1, 0x80, 0xd7, 0xff};
    constexpr core::Rgba purple_light{0x65, 0x2d, 0x90, 0xff};
    constexpr core::Rgba blue_dark{0x75, 0xbe, 0xff, 0xff};
    constexpr core::Rgba blue_light{0x00, 0x7a, 0xcc, 0xff};
    constexpr Own own[] = {
        {"symbolIcon.classForeground", orange_dark, orange_light},
        {"symbolIcon.constructorForeground", purple_dark, purple_light},
        {"symbolIcon.enumeratorForeground", orange_dark, orange_light},
        {"symbolIcon.enumeratorMemberForeground", blue_dark, blue_light},
        {"symbolIcon.eventForeground", orange_dark, orange_light},
        {"symbolIcon.fieldForeground", blue_dark, blue_light},
        {"symbolIcon.functionForeground", purple_dark, purple_light},
        {"symbolIcon.interfaceForeground", blue_dark, blue_light},
        {"symbolIcon.methodForeground", purple_dark, purple_light},
        {"symbolIcon.variableForeground", blue_dark, blue_light},
    };
    const bool light =
        kind == core::ThemeKind::light || kind == core::ThemeKind::high_contrast_light;
    for (const Own& entry : own) {
        if (entry.key == key) {
            return light ? entry.light : entry.dark;
        }
    }
    return std::nullopt;
}

// The registry's indent guides take the color of whitespace marks, which has these defaults.
std::optional<core::Rgba> guide_default(std::string_view key, core::ThemeKind kind) {
    if (key != "editorIndentGuide.background1" && key != "editorIndentGuide.activeBackground1") {
        return std::nullopt;
    }
    if (kind == core::ThemeKind::light) {
        return core::Rgba{0x33, 0x33, 0x33, 0x33};
    }
    if (kind == core::ThemeKind::high_contrast_light) {
        return core::Rgba{0xcc, 0xcc, 0xcc, 0xff};
    }
    return core::Rgba{0xe3, 0xe4, 0xe2, 0x29};
}

// Defaults of VS Code's registry for keys that the default themes do not set either, by kind of
// theme.
std::optional<core::Rgba> registry_default(std::string_view key, const core::ColorTheme& theme,
                                           core::ThemeKind kind) {
    if (const auto slider = slider_default(key, theme, kind)) {
        return slider;
    }
    if (const auto highlight = highlight_default(key, theme, kind)) {
        return highlight;
    }
    if (const auto guide = guide_default(key, kind)) {
        return guide;
    }
    if (const auto diagnostic = diagnostic_default(key, theme, kind)) {
        return diagnostic;
    }
    if (const auto symbol = symbol_icon_default(key, kind)) {
        return symbol;
    }
    // VS Code outlines the activity bar with the contrast border where a theme gives it no border.
    if (key == "contrastBorder" || key == "activityBar.border") {
        return contrast_border(theme, kind);
    }
    if (key == "editor.selectionForeground") {
        if (kind == core::ThemeKind::high_contrast_dark) {
            return core::Rgba{0x00, 0x00, 0x00, 0xff};
        }
        if (kind == core::ThemeKind::high_contrast_light) {
            return core::Rgba{0xff, 0xff, 0xff, 0xff};
        }
    }
    if (key == "editorGroup.border") {
        if (kind == core::ThemeKind::dark) {
            return core::Rgba{.red = 0x44, .green = 0x44, .blue = 0x44, .alpha = 0xff};
        }
        if (kind == core::ThemeKind::light) {
            return core::Rgba{.red = 0xe7, .green = 0xe7, .blue = 0xe7, .alpha = 0xff};
        }
    }
    if (key == "editorGroup.dropBackground") {
        if (kind == core::ThemeKind::dark) {
            return core::Rgba{.red = 0x53, .green = 0x59, .blue = 0x5d, .alpha = 0x80};
        }
        if (kind == core::ThemeKind::light) {
            return core::Rgba{.red = 0x26, .green = 0x77, .blue = 0xcb, .alpha = 0x2e};
        }
    }
    if (key == "scrollbar.shadow") {
        if (kind == core::ThemeKind::dark) {
            return core::Rgba{.red = 0, .green = 0, .blue = 0, .alpha = 0xff};
        }
        if (kind == core::ThemeKind::light) {
            return core::Rgba{.red = 0xdd, .green = 0xdd, .blue = 0xdd, .alpha = 0xff};
        }
    }
    if (key == "widget.shadow") {
        if (kind == core::ThemeKind::dark) {
            return core::Rgba{.red = 0, .green = 0, .blue = 0, .alpha = 0x5c};
        }
        if (kind == core::ThemeKind::light) {
            return core::Rgba{.red = 0, .green = 0, .blue = 0, .alpha = 0x29};
        }
    }
    // The registry's keycaps. High contrast themes have theirs from `high_contrast_default`.
    const bool light = kind == core::ThemeKind::light;
    if (key == "keybindingLabel.background") {
        return light ? core::Rgba{0xdd, 0xdd, 0xdd, 0x66} : core::Rgba{0x80, 0x80, 0x80, 0x2b};
    }
    if (key == "keybindingLabel.foreground") {
        return light ? core::Rgba{0x55, 0x55, 0x55, 0xff} : core::Rgba{0xcc, 0xcc, 0xcc, 0xff};
    }
    if (key == "keybindingLabel.border") {
        return light ? core::Rgba{0xcc, 0xcc, 0xcc, 0x66} : core::Rgba{0x33, 0x33, 0x33, 0x99};
    }
    if (key == "keybindingLabel.bottomBorder") {
        return light ? core::Rgba{0xbb, 0xbb, 0xbb, 0x66} : core::Rgba{0x44, 0x44, 0x44, 0x99};
    }
    if (key == "toolbar.hoverBackground" || key == "inputOption.hoverBackground") {
        if (kind == core::ThemeKind::dark) {
            return core::Rgba{.red = 0x5a, .green = 0x5d, .blue = 0x5e, .alpha = 0x50};
        }
        if (kind == core::ThemeKind::light) {
            return core::Rgba{.red = 0xb8, .green = 0xb8, .blue = 0xb8, .alpha = 0x50};
        }
    }
    return std::nullopt;
}

} // namespace

// Where a theme does not set a key, VS Code's color registry has a default for the kind of theme,
// which the editor does not have. The default theme of the same kind stands in for it: Dark 2026
// for dark themes and Light 2026 for light ones, high contrast included, except for the few high
// contrast colors of the registry that the editor has. A key that VS Code gives no default
// (`WorkbenchColorKey::optional`) stays unset unless the theme sets it, and a few keys that the
// default themes leave out have the registry's own default.
WorkbenchColors::Colors ThemeStore::compose(const Entry& entry, const core::ColorTheme& theme) {
    const bool light =
        entry.kind == core::ThemeKind::light || entry.kind == core::ThemeKind::high_contrast_light;
    const Entry* base = find(light ? "Light 2026" : "Dark 2026");
    std::optional<core::ColorTheme> base_theme;
    if (base && base->id != entry.id) {
        auto loaded =
            core::ColorTheme::load(base->file, base->kind, [](const std::filesystem::path& path) {
                return platform::read_file(path);
            });
        if (loaded) {
            base_theme = std::move(*loaded);
        } else {
            logger_->log(core::LogLevel::warning, "theme",
                         "The default theme '" + base->id +
                             "' cannot be loaded: " + loaded.error().message);
        }
    }

    WorkbenchColors::Colors table;
    for (const WorkbenchColorKey& key : WorkbenchColors::known_keys()) {
        auto color = own_color(theme, key);
        if (!color) {
            color = high_contrast_default(key.key, theme, entry.kind);
        }
        if (!color && base_theme && !key.optional) {
            color = own_color(*base_theme, key);
        }
        if (!color) {
            color = registry_default(key.key, theme, entry.kind);
        }
        if (color) {
            table.emplace(std::string(key.key), to_qcolor(*color));
        }
    }
    return table;
}

bool ThemeStore::apply(const Entry& entry, std::string* problem) {
    if (entry.id == current_) {
        return true;
    }
    auto loaded =
        core::ColorTheme::load(entry.file, entry.kind, [](const std::filesystem::path& path) {
            return platform::read_file(path);
        });
    if (!loaded) {
        *problem = "The color theme '" + entry.id + "' cannot be loaded: " + loaded.error().message;
        return false;
    }
    for (const std::string& warning : loaded->warnings()) {
        logger_->log(core::LogLevel::warning, "theme", warning);
    }

    auto token_theme = std::make_shared<const core::TokenTheme>(
        core::TokenTheme::from_json(loaded->token_colors()));
    for (const std::string& warning : token_theme->warnings()) {
        logger_->log(core::LogLevel::warning, "theme", entry.id + ": " + warning);
    }
    colors_.set_theme(compose(entry, *loaded), std::move(token_theme), entry.kind);
    current_ = entry.id;
    theme_ = std::move(*loaded);
    last_problem_.clear();
    emit changed();
    return true;
}

std::vector<std::vector<const ThemeStore::Entry*>> ThemeStore::picker_groups() const {
    std::vector<std::vector<const Entry*>> groups(3);
    for (const Entry& entry : themes_) {
        switch (entry.kind) {
        case core::ThemeKind::dark:
            groups[0].push_back(&entry);
            break;
        case core::ThemeKind::light:
            groups[1].push_back(&entry);
            break;
        case core::ThemeKind::high_contrast_dark:
        case core::ThemeKind::high_contrast_light:
            groups[2].push_back(&entry);
            break;
        }
    }
    const auto is_default = [](const Entry* entry) {
        return entry->id == "Dark 2026" || entry->id == "Light 2026";
    };
    for (std::vector<const Entry*>& group : groups) {
        std::ranges::stable_sort(group, [&](const Entry* a, const Entry* b) {
            if (is_default(a) != is_default(b)) {
                return is_default(a);
            }
            return QString::compare(QString::fromStdString(a->label),
                                    QString::fromStdString(b->label), Qt::CaseInsensitive) < 0;
        });
    }
    std::erase_if(groups, [](const auto& group) { return group.empty(); });
    return groups;
}

bool ThemeStore::select(std::string_view name, std::string_view fallback) {
    std::string problem;
    if (const Entry* entry = find(name)) {
        if (apply(*entry, &problem)) {
            return true;
        }
    } else if (themes_.empty()) {
        problem = "There are no color themes to choose from";
    } else {
        problem = "There is no color theme named '" + std::string(name) + "'";
    }
    report(problem);

    if (current_.empty() && !fallback.empty() && fallback != name) {
        if (const Entry* entry = find(fallback)) {
            std::string ignored;
            apply(*entry, &ignored);
        }
    }
    return false;
}

void ThemeStore::report(const std::string& problem) {
    logger_->log(core::LogLevel::error, "theme", problem);
    if (problem == last_problem_) {
        return;
    }
    last_problem_ = problem;
    emit load_failed(QString::fromStdString(problem));
}

} // namespace anvil::ui
