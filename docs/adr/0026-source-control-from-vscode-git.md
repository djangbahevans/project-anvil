# 0026. Source control is VS Code's Git extension

- Status: Accepted
- Date: 2026-12-02

## Context

VS Code shows the changed files of a repository in the Source Control view and commits them there, marks changed lines in the gutter, colors files in the Explorer and shows the branch in the status bar. All of it comes from the built-in extension `git` (`extensions/git`) and the extension `git-base`, which it depends on. The Git extension runs `git` itself, activates at startup (`activationEvents: ["*"]`), and uses the extension API for source control: `vscode.scm`, file decorations, a file system provider for the `git` scheme, status bar items, the diff editor, and several API proposals (`quickDiffProvider`, `scmHistoryProvider`, `scmActionButton`, `scmValidation` and others, listed in `enabledApiProposals`). The calls reach the editor as `MainThreadSCM`, `MainThreadDecorations` and related shapes in the extension host protocol.

The alternative is to call `git` from the editor. That needs less of the extension API and uses less memory, and every behavior (status, staging, commit, branches, the gutter, the colors, the authentication prompts) is then written and kept by Anvil, where the Git extension already has them with VS Code's wording and options.

## Decision

Source control is provided by running VS Code's `git` and `git-base` extensions unmodified in the extension host. The editor implements the parts of the extension API that they use:

- the `MainThreadSCM` service, with a Source Control view that shows the resource groups and the input box of each provider, and the count in the activity bar;
- file decorations, colored in the Explorer and the tabs;
- the gutter marks of changed lines, from the quick diff provider;
- the status bar item of the branch and its sync state;
- a diff editor for the commands that open one;
- the `git` file system scheme, and the API proposals that the extension enables.

The editor adds no `git` code of its own. Where `git` calls back into the editor as the editor of a commit message or as the asker of credentials, the extension's own scripts and local socket serve it, and the editor handles what reaches it ([#429](https://github.com/djangbahevans/project-anvil/issues/429) covers `--wait`).

## Consequences

- Source control behaves as in VS Code, including settings that start with `git.`, and later releases of the extension bring their changes with the pinned VS Code.
- The extension host is busy from startup, since the extension activates on `*`, and it runs `git` processes. The memory it adds is part of the extension host, not a new process, and is measured as part of the work.
- The editor needs the source control API, file decorations, a diff editor, input boxes and gutter marks, each as a unit of work of its own. Until they exist, the menu entries for source control have nothing to act on.
- Proposed APIs are available to an extension only when the extension host is told to enable them for it, and the editor does not do that yet. The first piece of work finds out how the extension host is told, and records it in the extension host protocol document.
- Writing `git` support in the editor would give lower memory use and no need for the extension API, but every behavior would be written and kept by Anvil, and extensions that use the `git` extension's API (`vscode.git`) would find nothing.
