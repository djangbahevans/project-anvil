#include "anvil/core/links.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::core;

namespace {

std::vector<std::string> urls(std::string_view line) {
    std::vector<std::string> result;
    for (const Link& link : links_in_line(line)) {
        result.push_back(link.url);
    }
    return result;
}

} // namespace

// The addresses that VS Code's link computer finds (scripts/generate-link-cases.mjs).
TEST(Links, AreTheOnesVsCodesLinkComputerFinds) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/link_cases.json");
    ASSERT_TRUE(file.is_open());
    const auto recorded = nlohmann::json::parse(file);
    ASSERT_GT(recorded["cases"].size(), 1000u);
    std::size_t found = 0;
    for (const auto& example : recorded["cases"]) {
        const std::string line = example["line"];
        // VS Code counts the columns in UTF-16 units, from 1.
        const auto byte_of = [&line](std::size_t column) {
            std::size_t units = 0;
            std::size_t at = 0;
            while (at < line.size() && units + 1 < column) {
                const auto lead = static_cast<unsigned char>(line[at]);
                const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
                units += length == 4 ? 2 : 1;
                at += length;
            }
            return at;
        };
        std::vector<Link> expected;
        for (const auto& link : example["links"]) {
            expected.push_back({byte_of(link[0]), byte_of(link[1]), link[2].get<std::string>()});
        }
        found += expected.size();
        ASSERT_EQ(links_in_line(line), expected) << example.dump();
    }
    EXPECT_GT(found, 3000u);
}

TEST(Links, AnAddressEndsWhereTheLinkComputerSaysItDoes) {
    EXPECT_EQ(urls("see http://a.b/c, then"), (std::vector<std::string>{"http://a.b/c"}));
    EXPECT_EQ(urls("(http://a.b/c)"), (std::vector<std::string>{"http://a.b/c"}))
        << "the bracket that the address is in";
    EXPECT_EQ(urls("http://a.b/(c)"), (std::vector<std::string>{"http://a.b/(c)"}))
        << "a bracket that it opens";
    EXPECT_EQ(urls("(http://a.b/(c)) [http://a.b/[d]] {http://a.b/{e}}"),
              (std::vector<std::string>{"http://a.b/(c)", "http://a.b/[d]", "http://a.b/{e}"}))
        << "not in the closing bracket of the one before it";
    EXPECT_EQ(urls("\"http://a.b/'c'\""), (std::vector<std::string>{"http://a.b/'c'"}))
        << "quotes inside the quotes it is in";
    EXPECT_EQ(urls("HTTPS://A.B and file:///x"),
              (std::vector<std::string>{"HTTPS://A.B", "file:///x"}));
    EXPECT_EQ(urls("http://a.b ftp://c.d http:/e"), (std::vector<std::string>{"http://a.b"}));
    EXPECT_TRUE(urls("no address").empty());
}

TEST(Links, LinkAtFindsTheAddressThatHasTheByteInIt) {
    const Text text = *Text::from_utf8("one http://a.b/c two\nhttps://d.e");
    const auto link = link_at(text, 8);
    ASSERT_TRUE(link);
    EXPECT_EQ(link->url, "http://a.b/c");
    EXPECT_EQ(link->begin, 4u);
    EXPECT_EQ(link->end, 16u);
    EXPECT_TRUE(link_at(text, 4)) << "its first byte";
    EXPECT_FALSE(link_at(text, 16)) << "the byte after it";
    EXPECT_FALSE(link_at(text, 2));
    const auto second = link_at(text, 25);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->begin, 21u) << "offsets are those of the text";
    EXPECT_EQ(second->url, "https://d.e");
}

TEST(Links, OnlyWebAndMailAddressesAreOpened) {
    EXPECT_TRUE(is_openable_link("http://a.b"));
    EXPECT_TRUE(is_openable_link("HTTPS://a.b"));
    EXPECT_TRUE(is_openable_link("mailto:a@b.c"));
    EXPECT_FALSE(is_openable_link("file:///etc/passwd"));
    EXPECT_FALSE(is_openable_link("ftp://a.b"));
    EXPECT_FALSE(is_openable_link("command:workbench.action.openSettings"));
    EXPECT_FALSE(is_openable_link("javascript:alert(1)"));
    EXPECT_FALSE(is_openable_link("a.b"));
}
