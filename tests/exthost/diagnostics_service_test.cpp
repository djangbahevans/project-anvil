#include "anvil/exthost/diagnostics_service.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::Diagnostic;
using anvil::core::DiagnosticSeverity;
using anvil::core::DiagnosticStore;
using anvil::core::Range;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

const json resource = {{"$mid", 1}, {"scheme", "file"}, {"path", "/a.ts"}};

// A marker with the fields that every one has.
json marker(const std::string& message, int severity = 8) {
    return {{"severity", severity}, {"message", message}, {"startLineNumber", 1},
            {"startColumn", 1},     {"endLineNumber", 1}, {"endColumn", 2}};
}

class DiagnosticsServiceTest : public ::testing::Test {
protected:
    DiagnosticsServiceTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          diagnostics_(router_, logger_) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        diagnostics_.set_observer(
            {.changed =
                 [this](const std::string& owner, std::vector<DiagnosticStore::Report> reports) {
                     changes_.emplace_back(owner, std::move(reports));
                 },
             .cleared = [this](const std::string& owner) { cleared_.push_back(owner); }});
    }

    // Sends a request from the extension host and returns what the session wrote in response.
    std::vector<RpcMessage> request(std::string method, const json& args) {
        EXPECT_TRUE(host_
                        .send_rpc(Request{++last_request_,
                                          static_cast<std::uint8_t>(ProxyId::MainThreadDiagnostics),
                                          std::move(method), JsonArgs{args.dump()}})
                        .has_value());
        return host_.drain_rpc();
    }

    // The diagnostics that one `$changeMany` of one resource reports.
    std::vector<Diagnostic> report(const json& markers) {
        changes_.clear();
        request("$changeMany",
                json::array({"lint", json::array({json::array({resource, markers, false})})}));
        EXPECT_EQ(changes_.size(), 1u);
        EXPECT_EQ(changes_.at(0).second.size(), 1u);
        return changes_.at(0).second.at(0).diagnostics;
    }

    Session session_;
    FakeHost host_;
    RequestRouter router_;
    std::shared_ptr<anvil::core::RecordingLogger> logger_;
    DiagnosticsService diagnostics_;
    std::vector<std::pair<std::string, std::vector<DiagnosticStore::Report>>> changes_;
    std::vector<std::string> cleared_;
    std::uint32_t last_request_ = 0;
};

} // namespace

TEST_F(DiagnosticsServiceTest, AMarkerIsReportedWithAllItsFields) {
    json full = {{"severity", 4},    {"message", "unused"}, {"source", "ts"},
                 {"code", "6133"},   {"tags", {1, 2}},      {"startLineNumber", 3},
                 {"startColumn", 5}, {"endLineNumber", 4},  {"endColumn", 9}};

    const auto found = report(json::array({full}));

    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0], (Diagnostic{.range = Range{{2, 4}, {3, 8}},
                                    .severity = DiagnosticSeverity::warning,
                                    .message = "unused",
                                    .source = "ts",
                                    .code = "6133",
                                    .code_target = "",
                                    .unnecessary = true,
                                    .deprecated = true}));
    EXPECT_EQ(changes_[0].first, "lint");
    EXPECT_EQ(changes_[0].second[0].resource.path, "/a.ts");
}

TEST_F(DiagnosticsServiceTest, TheSeveritiesAreThoseOfMarkerSeverity) {
    const auto found =
        report(json::array({marker("h", 1), marker("i", 2), marker("w", 4), marker("e", 8)}));

    ASSERT_EQ(found.size(), 4u);
    EXPECT_EQ(found[0].severity, DiagnosticSeverity::hint);
    EXPECT_EQ(found[1].severity, DiagnosticSeverity::information);
    EXPECT_EQ(found[2].severity, DiagnosticSeverity::warning);
    EXPECT_EQ(found[3].severity, DiagnosticSeverity::error);
}

TEST_F(DiagnosticsServiceTest, ACodeCanCarryTheAddressThatExplainsIt) {
    json linked = marker("rule");
    linked["code"] = {
        {"value", "no-unused"},
        {"target", {{"scheme", "https"}, {"authority", "example.org"}, {"path", "/rule"}}}};

    const auto found = report(json::array({linked}));

    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].code, "no-unused");
    EXPECT_EQ(found[0].code_target, "https://example.org/rule");
}

TEST_F(DiagnosticsServiceTest, AColumnOfNumberMaxValueIsTheEndOfTheLine) {
    json whole = marker("whole line");
    whole["endColumn"] = std::numeric_limits<double>::max();

    const auto found = report(json::array({whole}));

    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].range.end.column, anvil::core::end_of_line_column);
}

TEST_F(DiagnosticsServiceTest, NoMarkersMeansNoneLeft) {
    EXPECT_TRUE(report(nullptr).empty());
    EXPECT_TRUE(report(json::array()).empty());
}

TEST_F(DiagnosticsServiceTest, ADiagnosticOfTheWrongShapeIsLoggedAndTheOthersApply) {
    json no_message = marker("x");
    no_message.erase("message");
    json bad_severity = marker("x", 3);
    json bad_range = marker("x");
    bad_range["startColumn"] = 0;
    json bad_source = marker("x");
    bad_source["source"] = 7;
    json bad_code = marker("x");
    bad_code["code"] = {{"value", 7}};
    json bad_tags = marker("x");
    bad_tags["tags"] = "unnecessary";

    const auto found = report(json::array(
        {5, no_message, bad_severity, bad_range, bad_source, bad_code, bad_tags, marker("good")}));

    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].message, "good");
    EXPECT_EQ(logger_->entries().size(), 7u);
}

TEST_F(DiagnosticsServiceTest, AnEntryOfTheWrongShapeIsLoggedAndTheOthersApply) {
    const json good = json::array({resource, json::array({marker("good")})});
    request("$changeMany", json::array({"lint", json::array({7, json::array({resource}),
                                                             json::array({"no uri", nullptr}),
                                                             json::array({resource, 5}), good})}));

    ASSERT_EQ(changes_.size(), 1u);
    ASSERT_EQ(changes_[0].second.size(), 1u);
    EXPECT_EQ(changes_[0].second[0].diagnostics.size(), 1u);
    EXPECT_EQ(logger_->entries().size(), 4u);
}

TEST_F(DiagnosticsServiceTest, ClearNamesTheOwner) {
    const auto out = request("$clear", json::array({"lint"}));

    EXPECT_EQ(cleared_, (std::vector<std::string>{"lint"}));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_TRUE(std::holds_alternative<EmptyReply>(out[1]));
}
