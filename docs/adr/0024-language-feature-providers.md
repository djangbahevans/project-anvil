# 0024. Language features are asked for through one provider interface

- Status: Proposed
- Date: 2026-12-01

## Context

Language features come from two kinds of source: extensions that register providers through `vscode.languages`, and language servers ([0009](0009-scope-and-non-goals.md)). Hovers, completions, definitions and document symbols are asked for at a position or for a document, are answered later or not at all, and are often no longer wanted by the time an answer arrives. Several sources can answer for one document.

The layers constrain where an interface between the editor and its sources can live. `exthost` uses `core` and `platform` alone, `workbench` uses `exthost`, only `ui` uses Qt, and [the design](../design.md) gives the routing of language features to `workbench`. A language server client has no reason to depend on the extension host.

VS Code scores the selector of every provider against a document and orders the providers by score, then by the later registration (`src/vs/editor/common/languageFeatureRegistry.ts`). Each feature combines the answers in its own way: hover, definition and document symbols ask all providers, while completion asks the providers of one score and goes on to the next only when they give nothing (`src/vs/editor/contrib/suggest/browser/suggest.ts`).

Diagnostics are not covered: sources push them, and a store holds them.

This decision rests on the assumption that the editor has a language server client of its own, besides the extensions that bring theirs.

## Decision

`core` defines the data of each feature (hover, location, symbol, completion list) in the terms of the editor, with the positions and ranges of `core`, and one abstract provider interface for each feature. A source implements the interfaces of the features it has.

- A request names a document by its URI and version, and a position where the feature has one. A source keeps its own synchronized copy of the document.
- A request is asynchronous and runs on the editor's thread: the call returns a handle that cancels it, and its callback runs exactly once, with the result, an error or a cancellation. Cancelling completes the callback at once.
- A result that holds something in the source until it is no longer shown, such as the items of a completion list that can be resolved later, is an object whose destruction releases it.
- A registry in `workbench` holds the providers with their selectors, scores them as VS Code does, and gives those of a document in groups of equal score. Selector scoring itself is a function in `core`.
- `exthost` makes a provider for each registration of an extension and reports it, with its selector, through a callback, as `DocumentsService::Observer` reports what extensions do to documents. The window adds it to the registry and removes it when it is withdrawn or the extension host stops. A language server client does the same for each server.
- `ui` asks the registry, combines the answers as VS Code does for the feature, and drops an answer for a version of the document that is no longer current.

## Consequences

- Each feature has one path from the user interface to its sources, with one order among them, so a language server client adds providers and no user interface.
- The user interface is tested with providers written in C++, without a Node process.
- The types in `core` have to express what both the extension API and the Language Server Protocol give, and each source translates to them. A property that only one of the two has is added to a type when a feature shows it.
- A provider can be withdrawn while a request to it is in flight, so providers are shared objects that outlive their requests.

Calling a service of `exthost` from `ui` would need less code for the first feature, but a language server client would then need a second path, with the ordering and combining of the two written in `ui`, and testing the user interface would need an extension host.

Passing the JSON of the extension host protocol up to `ui` would avoid the types in `core`, but would tie the user interface to that wire format and make a language server client imitate it.

A registry in `exthost` would keep routing next to the registrations of extensions, but a language server client would then depend on the extension host layer.

Leaving language servers to extensions that bring their own client would need no interface between sources, but every language server would then need Node, which works against the aim of low memory use.
