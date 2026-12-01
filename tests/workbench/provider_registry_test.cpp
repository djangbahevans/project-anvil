#include "anvil/exthost/vscode_types.hpp"
#include "anvil/workbench/provider_registry.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <unordered_map>

using namespace anvil;
using nlohmann::json;
using workbench::ProviderRegistry;

namespace {

using Registry = ProviderRegistry<int>;

core::LanguageSelector language(std::string id, bool exclusive = false, bool builtin = false) {
    return {{.language = std::move(id), .exclusive = exclusive, .builtin = builtin}};
}

const core::Uri file{"file", "", "/a/b.ts", "", ""};

std::vector<int> values(const Registry::Providers& providers) {
    std::vector<int> result;
    for (const auto& provider : providers) {
        result.push_back(*provider);
    }
    return result;
}

std::vector<std::vector<int>> groups(const std::vector<Registry::Providers>& found) {
    std::vector<std::vector<int>> result;
    for (const auto& group : found) {
        result.push_back(values(group));
    }
    return result;
}

using Ids = std::vector<int>;
using Groups = std::vector<std::vector<int>>;

} // namespace

TEST(ProviderRegistry,
     GivesTheProvidersOfADocumentTheBestScoreFirstAndTheLaterOneFirstAmongEquals) {
    Registry registry;
    registry.add(language("*"), std::make_shared<int>(1));
    registry.add(language("ts"), std::make_shared<int>(2));
    registry.add(language("py"), std::make_shared<int>(3));
    registry.add(language("ts"), std::make_shared<int>(4));
    registry.add(language("*"), std::make_shared<int>(5));

    EXPECT_EQ(values(registry.ordered({file, "ts"})), (Ids{4, 2, 5, 1}));
    EXPECT_EQ(groups(registry.ordered_groups({file, "ts"})), (Groups{{4, 2}, {5, 1}}));
    EXPECT_EQ(values(registry.ordered({file, "py"})), (Ids{3, 5, 1}));
    EXPECT_TRUE(registry.ordered({file, "rust", false}).empty());
    EXPECT_TRUE(registry.ordered_groups({file, "rust", false}).empty());
}

TEST(ProviderRegistry, ABuiltInProviderComesAfterThoseOfExtensionsOfTheSameScore) {
    Registry registry;
    registry.add(language("ts", false, true), std::make_shared<int>(1));
    registry.add(language("ts"), std::make_shared<int>(2));
    registry.add(language("ts", false, true), std::make_shared<int>(3));
    registry.add(language("*"), std::make_shared<int>(4));

    EXPECT_EQ(values(registry.ordered({file, "ts"})), (Ids{2, 3, 1, 4}));
}

TEST(ProviderRegistry, AnExclusiveProviderServesAloneWhereItMatches) {
    Registry registry;
    registry.add(language("ts"), std::make_shared<int>(1));
    registry.add(language("ts", true), std::make_shared<int>(2));
    registry.add(language("py"), std::make_shared<int>(3));

    EXPECT_EQ(values(registry.ordered({file, "ts"})), (Ids{2}));
    EXPECT_EQ(values(registry.ordered({file, "py"})), (Ids{3}));
}

TEST(ProviderRegistry, ARemovedProviderIsGoneAndOneThatWasAskedForLivesOn) {
    Registry registry;
    const auto first = registry.add(language("ts"), std::make_shared<int>(1));
    registry.add(language("ts"), std::make_shared<int>(2));
    const Registry::Providers asked = registry.ordered({file, "ts"});
    const std::weak_ptr<int> weak = asked.back();

    EXPECT_TRUE(registry.remove(first));
    EXPECT_FALSE(registry.remove(first));

    EXPECT_EQ(registry.size(), 1u);
    EXPECT_EQ(values(registry.ordered({file, "ts"})), (Ids{2}));
    EXPECT_EQ(*weak.lock(), 1);
}

TEST(ProviderRegistry, AgreesWithVsCodesRegistryOnTheRecordedRegistrations) {
    std::ifstream stream(ANVIL_CORE_TEST_DATA_DIR "/language_feature_registry_cases.json");
    const auto recorded = json::parse(stream);
    const auto& cases = recorded.at("cases");
    ASSERT_GT(cases.size(), 100u);

    std::size_t queries = 0;
    for (const json& item : cases) {
        Registry registry;
        std::unordered_map<int, Registry::Id> ids;
        for (const json& step : item.at("steps")) {
            if (step.contains("register")) {
                const json& entry = step.at("register");
                const auto selector = exthost::language_selector_from_json(entry.at("selector"));
                ASSERT_TRUE(selector.has_value());
                const int id = entry.at("id");
                ids[id] = registry.add(*selector, std::make_shared<int>(id));
            } else if (step.contains("unregister")) {
                EXPECT_TRUE(registry.remove(ids.at(step.at("unregister").get<int>())));
            } else {
                const json& doc = step.at("query");
                const core::Uri resource{doc.at("scheme"), doc.at("authority"), doc.at("path"), "",
                                         ""};
                const std::string language_id = doc.at("language");
                const core::SelectorTarget target{resource, language_id,
                                                  doc.at("synchronized").get<bool>()};
                EXPECT_EQ(values(registry.ordered(target)), step.at("ordered").get<Ids>())
                    << step.dump();
                EXPECT_EQ(groups(registry.ordered_groups(target)), step.at("groups").get<Groups>())
                    << step.dump();
                ++queries;
            }
        }
    }
    EXPECT_GT(queries, 1000u);
}
