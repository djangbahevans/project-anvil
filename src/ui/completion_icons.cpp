#include "anvil/ui/completion_icons.hpp"

#include <array>

namespace anvil::ui {
namespace {

struct Entry {
    char16_t glyph;
    std::string_view color;
};

// By the number of the kind.
constexpr std::array<Entry, 29> entries{{
    {0xea8c, "symbolIcon.methodForeground"},           // method
    {0xea8c, "symbolIcon.functionForeground"},         // function
    {0xea8c, "symbolIcon.constructorForeground"},      // constructor
    {0xeb5f, "symbolIcon.fieldForeground"},            // field
    {0xea88, "symbolIcon.variableForeground"},         // variable
    {0xeb5b, "symbolIcon.classForeground"},            // class
    {0xea91, "symbolIcon.structForeground"},           // struct
    {0xeb61, "symbolIcon.interfaceForeground"},        // interface
    {0xea8b, "symbolIcon.moduleForeground"},           // module
    {0xeb65, "symbolIcon.propertyForeground"},         // property
    {0xea86, "symbolIcon.eventForeground"},            // event
    {0xeb64, "symbolIcon.operatorForeground"},         // operator
    {0xea96, "symbolIcon.unitForeground"},             // unit
    {0xea95, "symbolIcon.enumeratorForeground"},       // value
    {0xeb5d, "symbolIcon.constantForeground"},         // constant
    {0xea95, "symbolIcon.enumeratorForeground"},       // enum
    {0xeb5e, "symbolIcon.enumeratorMemberForeground"}, // enum member
    {0xeb62, "symbolIcon.keywordForeground"},          // keyword
    {0xea93, "symbolIcon.textForeground"},             // text
    {0xeb5c, "symbolIcon.colorForeground"},            // color
    {0xeb60, "symbolIcon.fileForeground"},             // file
    {0xea94, "symbolIcon.referenceForeground"},        // reference
    {0xeb5c, ""},                                      // custom color
    {0xea83, "symbolIcon.folderForeground"},           // folder
    {0xea92, "symbolIcon.typeParameterForeground"},    // type parameter
    {0xeb99, ""},                                      // user
    {0xeb0c, ""},                                      // issue
    {0xeb6d, ""},                                      // tool
    {0xeb66, "symbolIcon.snippetForeground"},          // snippet
}};

const Entry& entry_of(int kind) {
    constexpr int property = 9;
    const bool known = kind >= 0 && static_cast<std::size_t>(kind) < entries.size();
    return entries[static_cast<std::size_t>(known ? kind : property)];
}

} // namespace

char16_t completion_glyph(int kind) {
    return entry_of(kind).glyph;
}

std::string_view completion_color_key(int kind) {
    return entry_of(kind).color;
}

} // namespace anvil::ui
