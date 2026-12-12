#include "anvil/ui/snippet_variables.hpp"

#include <QTimeZone>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <regex>

TEST(SnippetEnvironmentTest, ClockValuesMatchTheRecordedResolver) {
    const QDateTime date(QDate(2024, 2, 29), QTime(23, 7, 5, 42), QTimeZone("UTC"));
    const auto values = anvil::ui::snippet_time(date);
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/snippet_variable_cases.json");
    const auto recorded = nlohmann::json::parse(file);
    EXPECT_EQ(nlohmann::json(values), recorded["cases"][0]["environment"]);
    const auto alias = anvil::ui::snippet_time(
        QDateTime(QDate(2024, 2, 29), QTime(23, 7, 5, 42), QTimeZone("Etc/UTC")));
    EXPECT_EQ(alias.at("CURRENT_TIMEZONE_NAME"), "UTC");
}

TEST(SnippetEnvironmentTest, TimezoneAndUnixValuesReferToTheSameInstant) {
    const QDateTime date(QDate(2024, 3, 1), QTime(4, 52, 5, 42), QTimeZone(5 * 3600 + 45 * 60));
    const auto values = anvil::ui::snippet_time(date);
    EXPECT_EQ(values.at("CURRENT_TIMEZONE_OFFSET"), "+05:45");
    EXPECT_EQ(values.at("CURRENT_DATE"), "01");
    EXPECT_EQ(values.at("CURRENT_HOUR"), "04");
    EXPECT_EQ(values.at("CURRENT_SECONDS_UNIX"), "1709248025");
    const auto negative = anvil::ui::snippet_time(
        QDateTime(QDate(2024, 2, 29), QTime(19, 37, 5, 42), QTimeZone(-3 * 3600 - 30 * 60)));
    EXPECT_EQ(negative.at("CURRENT_TIMEZONE_OFFSET"), "-03:30");
    EXPECT_EQ(negative.at("CURRENT_SECONDS_UNIX"), "1709248025");
}

TEST(SnippetEnvironmentTest, RandomValuesHaveTheDocumentedFormats) {
    for (int i = 0; i < 50; ++i) {
        EXPECT_TRUE(std::regex_match(anvil::ui::snippet_random("RANDOM"), std::regex("[0-9]{6}")));
        EXPECT_TRUE(
            std::regex_match(anvil::ui::snippet_random("RANDOM_HEX"), std::regex("[0-9a-f]{6}")));
        EXPECT_TRUE(std::regex_match(
            anvil::ui::snippet_random("UUID"),
            std::regex("[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}")));
    }
    EXPECT_NE(anvil::ui::snippet_random("UUID"), anvil::ui::snippet_random("UUID"));
}
