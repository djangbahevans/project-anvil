#include "anvil/exthost/vscode_types.hpp"

#include <gtest/gtest.h>

using namespace anvil::exthost;
using nlohmann::json;
namespace core = anvil::core;

TEST(VsCodeTypes, UriRoundTripsThroughJson) {
    const core::Uri uri{"https", "example.com", "/a/b", "q=1", "frag"};
    const auto back = uri_from_json(uri_to_json(uri));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, uri);
}

TEST(VsCodeTypes, UriJsonOmitsEmptyOptionalComponents) {
    const json encoded = uri_to_json(core::Uri::file("/a"));
    EXPECT_EQ(encoded, json::parse(R"({"$mid":1,"scheme":"file","path":"/a"})"));
}

TEST(VsCodeTypes, UriFromJsonAcceptsExtraFieldsAndRejectsMissingSchemes) {
    const auto uri = uri_from_json(json::parse(
        R"({"$mid":1,"scheme":"file","path":"/a","fsPath":"/a","external":"file:///a"})"));
    ASSERT_TRUE(uri.has_value());
    EXPECT_EQ(uri->path, "/a");
    EXPECT_FALSE(uri_from_json(json::parse(R"({"path":"/a"})")).has_value());
    EXPECT_FALSE(uri_from_json(json::parse("[]")).has_value());
}

TEST(VsCodeTypes, RangesAreOneBased) {
    const core::Range range{{0, 0}, {2, 5}};
    const json encoded = range_to_json(range);
    EXPECT_EQ(
        encoded,
        json::parse(R"({"startLineNumber":1,"startColumn":1,"endLineNumber":3,"endColumn":6})"));
    const auto back = range_from_json(encoded);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, range);
}

TEST(VsCodeTypes, RangeFromJsonRejectsMalformedAndZeroBasedValues) {
    EXPECT_FALSE(range_from_json(json::parse(R"({"startLineNumber":1})")).has_value());
    EXPECT_FALSE(
        range_from_json(
            json::parse(R"({"startLineNumber":0,"startColumn":1,"endLineNumber":1,"endColumn":1})"))
            .has_value());
    EXPECT_FALSE(
        range_from_json(
            json::parse(
                R"({"startLineNumber":"1","startColumn":1,"endLineNumber":1,"endColumn":1})"))
            .has_value());
}

TEST(VsCodeTypes, SelectionsConvertBetweenOffsetsAndPositions) {
    const core::Text text = *core::Text::from_utf8("ab\ncd");
    const core::Selection selection{4, 1}; // active end is before the anchor
    const json encoded = selection_to_json(selection, text);
    EXPECT_EQ(
        encoded,
        json::parse(
            R"({"selectionStartLineNumber":2,"selectionStartColumn":2,"positionLineNumber":1,"positionColumn":2})"));
    const auto back = selection_from_json(encoded, text);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, selection);
}

TEST(VsCodeTypes, SelectionColumnsCountUtf16Units) {
    const core::Text text = *core::Text::from_utf8("a\xF0\x9F\x98\x80z");
    const json encoded = selection_to_json({5, 5}, text);
    EXPECT_EQ(encoded["positionColumn"], 4); // a=1, the pair=2, so 'z' is column 4
}

namespace {

json symbol_json(const std::string& name, int kind, int line, json children = nullptr) {
    json result = {{"name", name},
                   {"detail", "d"},
                   {"kind", kind},
                   {"tags", json::array()},
                   {"range",
                    {{"startLineNumber", line},
                     {"startColumn", 1},
                     {"endLineNumber", line + 2},
                     {"endColumn", 2}}},
                   {"selectionRange",
                    {{"startLineNumber", line},
                     {"startColumn", 5},
                     {"endLineNumber", line},
                     {"endColumn", 9}}}};
    if (!children.is_null()) {
        result["children"] = std::move(children);
    }
    return result;
}

} // namespace

TEST(VsCodeTypes, ADocumentSymbolHasItsNamesRangesAndChildren) {
    json outer = symbol_json("Outer", 4, 1, json::array({symbol_json("run", 5, 2)}));
    outer["containerName"] = "ns";
    outer["tags"] = json::array({1});

    const auto symbol = document_symbol_from_json(outer);

    ASSERT_TRUE(symbol.has_value()) << symbol.error().message;
    EXPECT_EQ(symbol->name, "Outer");
    EXPECT_EQ(symbol->detail, "d");
    EXPECT_EQ(symbol->kind, core::SymbolKind::class_);
    EXPECT_TRUE(symbol->deprecated);
    EXPECT_EQ(symbol->container_name, "ns");
    EXPECT_EQ(symbol->range, (core::Range{{0, 0}, {2, 1}}));
    EXPECT_EQ(symbol->selection_range, (core::Range{{0, 4}, {0, 8}}));
    ASSERT_EQ(symbol->children.size(), 1u);
    EXPECT_EQ(symbol->children[0].name, "run");
    EXPECT_EQ(symbol->children[0].kind, core::SymbolKind::method);
    EXPECT_FALSE(symbol->children[0].deprecated);
    EXPECT_TRUE(symbol->children[0].children.empty());
}

TEST(VsCodeTypes, TheKindOfADocumentSymbolThatIsNotOneOfVsCodesIsAProperty) {
    for (const json& kind : {json(26), json(-1), json("class"), json(nullptr)}) {
        json source = symbol_json("x", 0, 1);
        source["kind"] = kind;
        const auto symbol = document_symbol_from_json(source);
        ASSERT_TRUE(symbol.has_value());
        EXPECT_EQ(symbol->kind, core::SymbolKind::property) << kind.dump();
    }
    json lacking = symbol_json("x", 0, 1);
    lacking.erase("kind");
    EXPECT_EQ(document_symbol_from_json(lacking)->kind, core::SymbolKind::property);
    EXPECT_EQ(document_symbol_from_json(symbol_json("x", 25, 1))->kind,
              core::SymbolKind::type_parameter);
    EXPECT_EQ(document_symbol_from_json(symbol_json("x", 0, 1))->kind, core::SymbolKind::file);
}

TEST(VsCodeTypes, ADocumentSymbolThatIsMalformedIsAnError) {
    EXPECT_FALSE(document_symbol_from_json(json("symbol")).has_value());
    json no_range = symbol_json("x", 5, 1);
    no_range.erase("range");
    EXPECT_FALSE(document_symbol_from_json(no_range).has_value());
    json zero_based = symbol_json("x", 5, 0);
    EXPECT_FALSE(document_symbol_from_json(zero_based).has_value());
    json bad_name = symbol_json("x", 5, 1);
    bad_name["name"] = 5;
    EXPECT_FALSE(document_symbol_from_json(bad_name).has_value());
    EXPECT_FALSE(
        document_symbol_from_json(symbol_json("x", 5, 1, json::array({"child"}))).has_value());
}

TEST(VsCodeTypes, ADocumentSymbolTreeThatNestsTooDeepIsAnError) {
    const auto nested = [](int depth) {
        json tree = symbol_json("leaf", 5, 1);
        for (int level = 0; level < depth; ++level) {
            tree = symbol_json("node", 5, 1, json::array({tree}));
        }
        return tree;
    };

    EXPECT_TRUE(document_symbol_from_json(nested(200)).has_value());
    EXPECT_FALSE(document_symbol_from_json(nested(300)).has_value());
}
