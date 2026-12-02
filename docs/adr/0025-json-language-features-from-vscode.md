# 0025. JSON suggestions, hovers and validation come from VS Code's JSON extension

- Status: Accepted
- Date: 2026-12-02

## Context

In VS Code, typing in `settings.json` suggests the keys of the settings and their values, a hover describes a setting, and an unknown key or a value of the wrong type is underlined. The same holds for `keybindings.json` and for files with a published schema, such as `package.json` and `tsconfig.json`. The behavior comes from JSON schemas and from the built-in extension `json-language-features` (`extensions/json-language-features`), which starts a JSON language server and registers its providers through `vscode.languages`.

The extension is activated by `onLanguage:json` and `onLanguage:jsonc`. It gets the schemas of the settings and of the keybindings from the `vscode://schemas/...` URLs that the built-in extension `configuration-editing` associates with those files in `contributes.jsonValidation`. Its client reads a `vscode:` URL with `workspace.fs.readFile` (`client/src/jsonClient.ts`), so a file system provider for that scheme has to answer.

The alternative is suggestions made by the editor for `settings.json` and `keybindings.json` from its own list of settings and commands. They cost less memory and do not wait for the language feature providers of extensions ([0024](0024-language-feature-providers.md)), but they cover two files, and the code is a second implementation of what the extension already does.

## Decision

JSON files get their suggestions, hovers and validation from `json-language-features`, run unmodified in the extension host as other extensions are ([0005](0005-reuse-upstream-extension-host.md)).

- The editor provides the `vscode` file system scheme to the extension host and answers `vscode://schemas/settings/user`, `vscode://schemas/settings/default` and `vscode://schemas/keybindings` from its list of settings and commands. The list of settings is the one that describes every setting with its type, default, allowed values and description, including the settings that extensions contribute.
- The suggestions, hovers and diagnostics reach the editor through the providers of extensions and the diagnostics that they report, which are the work of the language feature providers; the editor has no JSON-specific code besides the schemas.
- The language server runs in a Node process that the extension starts from the extension host, only while a JSON document is open.

## Consequences

- JSON files with a schema behave as in VS Code, and a schema that a user or an extension associates with a file works without changes to the editor.
- The editor depends on the language feature providers, on a completion list in the editor, and on the description of every setting. Settings suggestions arrive when those do.
- A JSON file open in the editor costs a second Node process, which weighs against the aim of low memory use. The cost is paid only while such a file is open.
- The schemas of the settings and of the keybindings are generated from the editor's own lists, so a setting or a command that is not in them is not suggested; the list of settings is kept complete by a test.
- The extension uses the API proposal `extensionsAny`, which the extension host has to enable for it; the work on source control ([0026](0026-source-control-from-vscode-git.md)) records how.
- A schema that the language server downloads from the web is subject to `json.schemaDownload.enable` as in VS Code.

Suggestions made by the editor would stay light and would not need a second process, but they would be written for two files, would drift from VS Code's wording and order, and would not serve any other schema.
