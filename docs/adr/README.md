# Architecture Decision Records

Each ADR records one architectural decision: the context, the choice, and its consequences. An accepted ADR is not edited except to correct errors or to mark it superseded, wholly or in part; a changed decision is a new ADR that supersedes the old one.

## Statuses

- **Proposed**: the direction is chosen but depends on an unvalidated assumption stated in the ADR, or the maintainer has not yet decided.
- **Accepted**: in force.
- **Superseded by NNNN**: replaced by a later ADR.
- **Accepted, in part superseded by NNNN**: in force except for what the later ADR names, in its context, as replaced.

## Adding an ADR

Copy [template.md](template.md) to `NNNN-short-title.md` using the next free number, and add a row to the index below.

## Index

| # | Title | Status |
| --- | --- | --- |
| [0001](0001-record-architecture-decisions.md) | Record architecture decisions | Accepted |
| [0002](0002-language-and-build-system.md) | C++23 with CMake and vcpkg | Accepted |
| [0003](0003-ui-toolkit-qt6-widgets.md) | Qt 6 Widgets for UI chrome | Accepted |
| [0004](0004-extension-host-node-child-process.md) | Run extensions in a Node child process | Accepted |
| [0005](0005-reuse-upstream-extension-host.md) | Reuse the upstream VS Code extension host | Accepted |
| [0006](0006-editor-core-and-text-encoding.md) | Toolkit-independent editor core with a UTF-8 rope buffer | Accepted |
| [0007](0007-extension-registry-open-vsx.md) | Open VSX as the extension registry | Proposed |
| [0008](0008-cross-platform-from-the-start.md) | Cross-platform from the start, Linux first | Accepted |
| [0009](0009-scope-and-non-goals.md) | Scope and non-goals | Accepted |
| [0010](0010-syntax-highlighting.md) | tree-sitter for syntax highlighting | Accepted |
| [0011](0011-document-model.md) | Document model with edit-based undo history | Accepted |
| [0012](0012-editing-commands-in-core.md) | Editing commands in the core, painting in the view | Accepted |
| [0013](0013-pcre2-for-search.md) | PCRE2 for regular expressions and case folding in search | Accepted |
| [0014](0014-workbench-layout.md) | Workbench window built from fixed parts in a purpose-built layout | Accepted |
| [0015](0015-custom-title-bar.md) | Custom title bar on Linux and Windows, native frame and global menu on macOS | Accepted |
| [0016](0016-opening-a-folder-restarts-the-extension-host.md) | Opening or closing a folder restarts the extension host | Accepted, in part superseded by 0021 and 0022 |
| [0017](0017-commands-change-settings-by-editing-the-file.md) | Commands change settings by editing the settings file in place | Accepted |
| [0018](0018-word-wrap-by-rows.md) | Word wrap breaks lines into rows by columns, computed in the core | Accepted |
| [0019](0019-editor-state-store.md) | The editor keeps its window state in a store of its own | Accepted, in part superseded by 0021 |
| [0020](0020-listing-workspace-files.md) | The files of a workspace are listed with ripgrep when they are asked for | Accepted |
| [0021](0021-layout-of-an-opened-folder.md) | A folder opened in a running window takes its own layout | Accepted, in part superseded by 0022 |
| [0022](0022-editors-of-an-opened-folder.md) | A folder opened in a running window brings its own editors | Accepted, in part superseded by 0023 |
| [0023](0023-empty-editor-area.md) | A window with nothing to show has an empty editor area | Accepted |
| [0024](0024-language-feature-providers.md) | Language features are asked for through one provider interface | Accepted |
| [0025](0025-json-language-features-from-vscode.md) | JSON suggestions, hovers and validation come from VS Code's JSON extension | Accepted |
| [0026](0026-source-control-from-vscode-git.md) | Source control is VS Code's Git extension | Accepted |
