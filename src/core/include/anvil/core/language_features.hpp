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

// A document in a version of it, for the features that are asked for the whole of it.
struct VersionedDocument {
    Uri resource = {};
    std::uint64_t version = 0;
};

// What a symbol is, with the numbers of VS Code's `SymbolKind`.
enum class SymbolKind : std::uint8_t {
    file,
    module,
    ns,
    package,
    class_,
    method,
    property,
    field,
    constructor,
    enum_,
    interface,
    function,
    variable,
    constant,
    string,
    number,
    boolean,
    array,
    object,
    key,
    null,
    enum_member,
    struct_,
    event,
    operator_,
    type_parameter,
};

// The symbol of a document, such as a function or a class, as VS Code's `DocumentSymbol`.
struct DocumentSymbol {
    std::string name = {};
    std::string detail = {};
    SymbolKind kind = SymbolKind::property;
    bool deprecated = false;
    // The symbol that holds this one, when the source says it: the symbols that are not children of
    // another can still belong to a class by name.
    std::string container_name = {};
    // The whole of the symbol, such as a function with its body, and the part that names it.
    Range range = {};
    Range selection_range = {};
    std::vector<DocumentSymbol> children = {};

    bool operator==(const DocumentSymbol&) const = default;
};

class DocumentSymbolProvider {
public:
    virtual ~DocumentSymbolProvider() = default;

    // The symbols of the document as a tree, in the order the source gives them.
    virtual RequestHandle
    provide_document_symbols(const VersionedDocument& document,
                             RequestCallback<std::vector<DocumentSymbol>> done) = 0;
};

class DefinitionProvider {
public:
    virtual ~DefinitionProvider() = default;

    // Where the symbol at the position is defined. No place is an empty list.
    virtual RequestHandle provide_definition(const DocumentPosition& at,
                                             RequestCallback<std::vector<LocationLink>> done) = 0;
};

} // namespace anvil::core
