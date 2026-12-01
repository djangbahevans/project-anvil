#pragma once

#include "anvil/core/text.hpp"
#include "anvil/core/uri.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The language features that a source answers, in the terms of the editor: a source is an
// extension, or a language server, and implements the interfaces of the features it has
// (ADR 0024, language feature providers).
namespace anvil::core {

// Why a request ended without a result.
struct RequestError {
    enum class Kind { cancelled, failed };

    Kind kind = Kind::failed;
    std::string message;

    static RequestError cancelled() {
        return {Kind::cancelled, "the request was cancelled"};
    }
    static RequestError failed(std::string message) {
        return {Kind::failed, std::move(message)};
    }
};

// A request runs on the editor's thread and is answered later, or not at all if it is cancelled.
// Its callback runs exactly once, with the result or the reason there is none; it may run before
// the call that made the request returns.
template <class Result>
using RequestCallback = std::function<void(std::expected<Result, RequestError>)>;

// What a request returns, to cancel it.
class RequestHandle {
public:
    RequestHandle() = default;
    // `cancel` ends the request and runs its callback with a cancelled error, and does nothing for
    // a request that has its answer already.
    explicit RequestHandle(std::function<void()> cancel) : cancel_(std::move(cancel)) {}

    void cancel() const {
        if (cancel_) {
            cancel_();
        }
    }

private:
    std::function<void()> cancel_;
};

// A position in a version of a document. A source keeps its own synchronized copy of the document,
// and answers for the position in the text it has.
struct DocumentPosition {
    Uri resource = {};
    std::uint64_t version = 0;
    Position position = {};
};

// A place in a document that a definition leads to, as VS Code's `LocationLink`.
struct LocationLink {
    Uri resource = {};
    // The whole of what is defined, such as a function with its body.
    Range range = {};
    // The part of it that names it, which the editor shows; the whole `range` when not given.
    std::optional<Range> selection = std::nullopt;
    // What the request was made for, such as the word at the position, which the editor marks
    // when the pointer is over it.
    std::optional<Range> origin = std::nullopt;

    // Where the editor puts the cursor.
    const Range& target() const {
        return selection ? *selection : range;
    }

    bool operator==(const LocationLink&) const = default;
};

class DefinitionProvider {
public:
    virtual ~DefinitionProvider() = default;

    // Where the symbol at the position is defined. No place is an empty list.
    virtual RequestHandle provide_definition(const DocumentPosition& at,
                                             RequestCallback<std::vector<LocationLink>> done) = 0;
};

} // namespace anvil::core
