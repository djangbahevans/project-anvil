#include "anvil/core/diagnostics.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <map>
#include <random>
#include <tuple>

using anvil::core::Diagnostic;
using anvil::core::DiagnosticSeverity;
using anvil::core::DiagnosticStore;
using anvil::core::Uri;

namespace {

const Uri a_file{"file", "", "/a", "", ""};
const Uri b_file{"file", "", "/b", "", ""};

Diagnostic diagnostic(std::string message,
                      DiagnosticSeverity severity = DiagnosticSeverity::error) {
    return {.range = {}, .severity = severity, .message = std::move(message)};
}

std::vector<std::string> messages(const DiagnosticStore& store, const Uri& resource) {
    std::vector<std::string> result;
    for (const Diagnostic& found : store.of(resource)) {
        result.push_back(found.message);
    }
    return result;
}

class DiagnosticStoreTest : public ::testing::Test {
protected:
    DiagnosticStoreTest() {
        store_.add_listener([this](std::span<const Uri> changed) {
            std::vector<std::string> paths;
            for (const Uri& uri : changed) {
                paths.push_back(uri.path);
            }
            notifications_.push_back(std::move(paths));
        });
    }

    DiagnosticStore store_;
    std::vector<std::vector<std::string>> notifications_;
};

using Notifications = std::vector<std::vector<std::string>>;
using Messages = std::vector<std::string>;

} // namespace

TEST_F(DiagnosticStoreTest, AReportReplacesWhatTheOwnerSaidOfTheResource) {
    store_.report("x", "lint", {{a_file, {diagnostic("one"), diagnostic("two")}}});
    store_.report("x", "types", {{a_file, {diagnostic("three")}}});
    store_.report("x", "lint", {{a_file, {diagnostic("four")}}});

    EXPECT_EQ(messages(store_, a_file), (Messages{"four", "three"}));
    EXPECT_TRUE(messages(store_, b_file).empty());
}

TEST_F(DiagnosticStoreTest, ListenersHearOfEveryResourceReportedOnOncePerReport) {
    store_.report("x", "lint",
                  {{a_file, {diagnostic("one")}},
                   {b_file, {diagnostic("two")}},
                   {a_file, {diagnostic("three")}}});
    EXPECT_EQ(notifications_, (Notifications{{"/a", "/b"}}));

    notifications_.clear();
    store_.report("x", "lint", {{a_file, {diagnostic("three")}}, {b_file, {diagnostic("new")}}});
    EXPECT_EQ(notifications_, (Notifications{{"/a", "/b"}}))
        << "a source that says the same again has looked at the text again";
}

TEST_F(DiagnosticStoreTest, EachReportOfAnOwnerOnAResourceHasARevisionOfItsOwn) {
    store_.report("x", "lint", {{a_file, {diagnostic("one")}}});
    store_.report("x", "types", {{a_file, {diagnostic("two")}}});
    const auto first = store_.groups(a_file);
    ASSERT_EQ(first.size(), 2u);
    EXPECT_EQ(first[0].reporter, "x");
    EXPECT_EQ(first[0].owner, "lint");
    EXPECT_EQ(first[0].diagnostics->at(0).message, "one");
    const std::uint64_t lint = first[0].revision;
    const std::uint64_t types = first[1].revision;

    store_.report("x", "lint", {{a_file, {diagnostic("one")}}});

    const auto second = store_.groups(a_file);
    EXPECT_NE(second[0].revision, lint);
    EXPECT_EQ(second[1].revision, types);
    EXPECT_TRUE(store_.groups(b_file).empty());
}

TEST_F(DiagnosticStoreTest, NothingIsSaidWhenNothingChanges) {
    store_.report("x", "lint", {{a_file, {}}});
    store_.clear("x", "lint");
    store_.clear("x");
    EXPECT_TRUE(notifications_.empty());
}

TEST_F(DiagnosticStoreTest, AReportOfNoneRemovesTheResource) {
    store_.report("x", "lint", {{a_file, {diagnostic("one")}}});
    notifications_.clear();

    store_.report("x", "lint", {{a_file, {}}});

    EXPECT_TRUE(messages(store_, a_file).empty());
    EXPECT_EQ(store_.counts(), DiagnosticStore::Counts{});
    EXPECT_EQ(notifications_, (Notifications{{"/a"}}));
}

TEST_F(DiagnosticStoreTest, ClearingAnOwnerOrAReporterLeavesTheOthers) {
    store_.report("x", "lint", {{a_file, {diagnostic("x lint")}}, {b_file, {diagnostic("b")}}});
    store_.report("x", "types", {{a_file, {diagnostic("x types")}}});
    store_.report("y", "lint", {{a_file, {diagnostic("y lint")}}});
    notifications_.clear();

    store_.clear("x", "lint");
    EXPECT_EQ(messages(store_, a_file), (Messages{"x types", "y lint"}));
    EXPECT_TRUE(messages(store_, b_file).empty());
    EXPECT_EQ(notifications_, (Notifications{{"/a", "/b"}}));

    store_.clear("x");
    EXPECT_EQ(messages(store_, a_file), (Messages{"y lint"}));
    EXPECT_EQ(store_.counts().errors, 1u);
}

TEST_F(DiagnosticStoreTest, ErrorsWarningsAndInformationAreCountedAndHintsAreNot) {
    store_.report(
        "x", "lint",
        {{a_file,
          {diagnostic("e", DiagnosticSeverity::error), diagnostic("w", DiagnosticSeverity::warning),
           diagnostic("i", DiagnosticSeverity::information),
           diagnostic("h", DiagnosticSeverity::hint)}},
         {b_file, {diagnostic("w2", DiagnosticSeverity::warning)}}});
    EXPECT_EQ(store_.counts(),
              (DiagnosticStore::Counts{.errors = 1, .warnings = 2, .information = 1}));
}

TEST_F(DiagnosticStoreTest, TheResourcesAreThoseThatHaveDiagnostics) {
    store_.report("x", "lint", {{b_file, {diagnostic("b")}}, {a_file, {diagnostic("a")}}});
    EXPECT_EQ(store_.resources(), (std::vector<Uri>{a_file, b_file}));

    store_.report("x", "lint", {{a_file, {}}});
    EXPECT_EQ(store_.resources(), (std::vector<Uri>{b_file}));
}

// Random reports and removals against a flat list of what each owner last said of each resource.
TEST_F(DiagnosticStoreTest, RandomOperationsAgreeWithAFlatModel) {
    std::mt19937 random(501);
    const auto pick = [&](int count) {
        return std::uniform_int_distribution<int>(0, count - 1)(random);
    };
    const std::vector<std::string> reporters = {"x", "y"};
    const std::vector<std::string> owners = {"lint", "types"};
    const std::vector<Uri> resources = {a_file, b_file};
    std::map<std::tuple<std::string, std::string, std::string>, std::vector<Diagnostic>> model;

    for (int step = 0; step < 3000; ++step) {
        const std::string reporter = reporters[static_cast<std::size_t>(pick(2))];
        const std::string owner = owners[static_cast<std::size_t>(pick(2))];
        const Uri resource = resources[static_cast<std::size_t>(pick(2))];
        const int operation = pick(10);
        if (operation == 0) {
            store_.clear(reporter, owner);
            std::erase_if(model, [&](const auto& entry) {
                return std::get<1>(entry.first) == reporter && std::get<2>(entry.first) == owner;
            });
        } else if (operation == 1) {
            store_.clear(reporter);
            std::erase_if(model,
                          [&](const auto& entry) { return std::get<1>(entry.first) == reporter; });
        } else {
            std::vector<Diagnostic> given;
            for (int i = pick(4); i > 0; --i) {
                given.push_back(
                    diagnostic(std::to_string(pick(3)), static_cast<DiagnosticSeverity>(pick(4))));
            }
            store_.report(reporter, owner, {{resource, given}});
            model[{resource.path, reporter, owner}] = given;
        }

        DiagnosticStore::Counts expected_counts;
        std::map<std::string, std::vector<Diagnostic>> expected;
        for (const auto& [key, diagnostics] : model) {
            auto& list = expected[std::get<0>(key)];
            for (const Diagnostic& each : diagnostics) {
                list.push_back(each);
                expected_counts.errors += each.severity == DiagnosticSeverity::error ? 1 : 0;
                expected_counts.warnings += each.severity == DiagnosticSeverity::warning ? 1 : 0;
                expected_counts.information +=
                    each.severity == DiagnosticSeverity::information ? 1 : 0;
            }
        }
        for (const Uri& uri : resources) {
            ASSERT_EQ(store_.of(uri), expected[uri.path]) << "step " << step;
        }
        ASSERT_EQ(store_.counts(), expected_counts) << "step " << step;
    }
}
