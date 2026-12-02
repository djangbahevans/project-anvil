#include "anvil/ui/symbol_icons.hpp"

#include "anvil/ui/codicons.hpp"

#include <array>

namespace anvil::ui {
namespace {

struct Entry {
    char16_t glyph;
    std::string_view color;
};

// By the number of the kind.
constexpr std::array<Entry, 26> entries{{
    {0xeb60, "symbolIcon.fileForeground"},             // file
    {0xea8b, "symbolIcon.moduleForeground"},           // module
    {0xea8b, "symbolIcon.namespaceForeground"},        // namespace
    {0xea8b, "symbolIcon.packageForeground"},          // package
    {0xeb5b, "symbolIcon.classForeground"},            // class
    {0xea8c, "symbolIcon.methodForeground"},           // method
    {0xeb65, "symbolIcon.propertyForeground"},         // property
    {0xeb5f, "symbolIcon.fieldForeground"},            // field
    {0xea8c, "symbolIcon.constructorForeground"},      // constructor
    {0xea95, "symbolIcon.enumeratorForeground"},       // enum
    {0xeb61, "symbolIcon.interfaceForeground"},        // interface
    {0xea8c, "symbolIcon.functionForeground"},         // function
    {0xea88, "symbolIcon.variableForeground"},         // variable
    {0xeb5d, "symbolIcon.constantForeground"},         // constant
    {0xeb8d, "symbolIcon.stringForeground"},           // string
    {0xea90, "symbolIcon.numberForeground"},           // number
    {0xea8f, "symbolIcon.booleanForeground"},          // boolean
    {0xea8a, "symbolIcon.arrayForeground"},            // array
    {0xea8b, "symbolIcon.objectForeground"},           // object
    {0xea93, "symbolIcon.keyForeground"},              // key
    {0xea8f, "symbolIcon.nullForeground"},             // null
    {0xeb5e, "symbolIcon.enumeratorMemberForeground"}, // enum member
    {0xea91, "symbolIcon.structForeground"},           // struct
    {0xea86, "symbolIcon.eventForeground"},            // event
    {0xeb64, "symbolIcon.operatorForeground"},         // operator
    {0xea92, "symbolIcon.typeParameterForeground"},    // type parameter
}};

const Entry& entry_of(core::SymbolKind kind) {
    return entries[static_cast<std::size_t>(kind)];
}

} // namespace

char16_t symbol_glyph(core::SymbolKind kind) {
    return entry_of(kind).glyph;
}

std::string_view symbol_color_key(core::SymbolKind kind) {
    return entry_of(kind).color;
}

std::optional<QuickPickIcon> symbol_pick_icon(core::SymbolKind kind,
                                              const WorkbenchColors& colors) {
    const QString family = codicon_font_family();
    if (family.isEmpty()) {
        return std::nullopt;
    }
    const QuickPickGlyph glyph{symbol_glyph(kind), colors.color(symbol_color_key(kind))};
    return QuickPickIcon{.font_family = family, .dark = glyph, .light = glyph};
}

} // namespace anvil::ui
