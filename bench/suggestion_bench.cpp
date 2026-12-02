// Benchmarks of filtering and ordering suggestions, over a list as long as a language server
// returns for an empty prefix.
//   cmake --preset linux-clang-release -DANVIL_BUILD_BENCHMARKS=ON
//   cmake --build --preset linux-clang-release --target anvil_suggestion_bench
//   build/linux-clang-release/bin/anvil_suggestion_bench
#include "anvil/core/suggestion_filter.hpp"

#include <benchmark/benchmark.h>
#include <string>
#include <vector>

using namespace anvil::core;

namespace {

// Names shaped like those of a C++ standard library, from a fixed vocabulary.
std::vector<SuggestionItem> make_items(std::size_t count) {
    const std::vector<std::string> first = {"get",     "set",    "find",  "make", "push", "pop",
                                            "emplace", "insert", "erase", "to",   "is",   "has"};
    const std::vector<std::string> second = {"Value",   "Index",  "Name",   "String", "Range",
                                             "Element", "Handle", "Buffer", "Option", "Result"};
    std::vector<SuggestionItem> items;
    items.reserve(count);
    for (std::size_t i = 0; items.size() < count; ++i) {
        SuggestionItem item;
        item.label = first[i % first.size()] + second[(i / 12) % second.size()] + std::to_string(i);
        items.push_back(std::move(item));
    }
    return items;
}

void filter_all(benchmark::State& state, const char* typed, bool graceful) {
    std::vector<SuggestionItem> items = make_items(static_cast<std::size_t>(state.range(0)));
    SuggestionOptions options;
    options.filter_graceful = graceful;
    for (auto _ : state) {
        SuggestionModel model(items, 0, options);
        benchmark::DoNotOptimize(model.filter(typed).size());
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}

void BM_FilterShortText(benchmark::State& state) {
    filter_all(state, "gv", true);
}
void BM_FilterLongerText(benchmark::State& state) {
    filter_all(state, "getValue1", true);
}
void BM_FilterNoMatch(benchmark::State& state) {
    filter_all(state, "zzq", true);
}
void BM_FilterShortTextWithoutTolerance(benchmark::State& state) {
    filter_all(state, "gv", false);
}

void BM_TypeOnFromTheSuggestionsLeft(benchmark::State& state) {
    std::vector<SuggestionItem> items = make_items(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        state.PauseTiming();
        SuggestionModel model(items, 0);
        model.filter("g");
        state.ResumeTiming();
        benchmark::DoNotOptimize(model.filter("ge").size());
    }
}

} // namespace

BENCHMARK(BM_FilterShortText)->Arg(2000)->Arg(5000);
BENCHMARK(BM_FilterLongerText)->Arg(2000)->Arg(5000);
BENCHMARK(BM_FilterNoMatch)->Arg(2000)->Arg(5000);
BENCHMARK(BM_FilterShortTextWithoutTolerance)->Arg(5000);
BENCHMARK(BM_TypeOnFromTheSuggestionsLeft)->Arg(5000);
