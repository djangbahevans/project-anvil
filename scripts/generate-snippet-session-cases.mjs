// Records what VS Code's own snippet controller does, as tests/core/data/snippet_session_cases.json:
// inserting a snippet, moving between its tab stops, leaving it, and typing, deleting, moving the
// carets, completing and undoing in between, with the text, the selections and the state of the
// session after every step. tests/core/snippet_session_test.cpp replays the cases against
// core::EditController. A session ends when its insertion is undone. Cases in which the ranges that
// the cursors replace overlap, which the editor refuses, or touch, which makes the controller pair
// cursors with the wrong copies, are left out, as are those with an insertion that changes nothing,
// which leaves an undo step without a change. A step that moves between tab stops is taken only
// where its key is bound.
//   node scripts/generate-snippet-session-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/snippet_session_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { CoreEditingCommands, CoreNavigationCommands } = await load('editor/browser/coreCommands.js');
const { SnippetController2 } = await load('editor/contrib/snippet/browser/snippetController2.js');
const { SnippetParser } = await load('editor/contrib/snippet/browser/snippetParser.js');
const { ServiceCollection } = await load('platform/instantiation/common/serviceCollection.js');
const { ILabelService } = await load('platform/label/common/label.js');
const { IWorkspaceContextService } = await load('platform/workspace/common/workspace.js');

const { between, chance, pick, selectionsFor } = corpus(20261208);

const lineChoices = [
    '',
    '',
    '    ',
    '\t',
    'one',
    '    two',
    '\t\tthree four',
    'ab cd ef',
    '  if (x) {',
    '}',
    'x = fo',
    ' \t mixed',
];

const templates = [
    '(${1:a}, ${2:b}$1)\n\t$0',
    'for (${1:i} = 0; $1 < ${2:n}; $1++) {\n\t$0\n}',
    'if (${1:condition}) {\n\t$0\n}',
    'foo($1)',
    'foo($0)',
    'foo($1)$0',
    '$1$2$3',
    '${1:}${2:x}$0',
    '${1:a}$2${3:c}',
    '${1:outer ${2:inner} end} ${3:last}$0',
    '${1:outer ${2:inner}}$0 $2',
    '${2:b} ${1:a}',
    '${0:all}',
    'a${0:z}b',
    '$0 ${1:one}',
    '${1|yes,no|} $2 ${1}',
    '${1:multi\nline}\n$2\n',
    '\n$1\n  $0',
    '\t${1:t}\n\t\t${2:tt}\n    ${3:s}',
    '"$1": ${2:null}$0',
    '${1:x} ${1:y} $1',
    'é ${1:ü} 中$0',
    '${1}',
    'plain text',
    'plain\n  lines',
    '$0',
];

const piece = () =>
    pick([
        () => pick(['a', 'bc', ' ', '(', ')', ', ', ' = ', '.', '\n', '\n\t', '\n  ', '\t']),
        () => '$' + between(0, 3),
        () => '${' + between(1, 3) + ':' + pick(['', 'v', 'name', 'a b', 'x\ny']) + '}',
        () => '${' + between(1, 2) + ':in ${' + between(3, 4) + ':ner} out}',
    ])();
const template = () => (chance(0.5) ? pick(templates) : Array.from({ length: between(1, 6) }, piece).join(''));

const navigation = ['left', 'right', 'selectLeft', 'end'];

const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];

function run(options, lines, selections, planned = null, nested = false) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(
            disposables,
            new ServiceCollection(
                [ILabelService, { getUriLabel: (uri) => uri.fsPath }],
                [IWorkspaceContextService, { getWorkspace: () => ({ folders: [] }), getWorkspaceFolder: () => null }],
            ),
        );
        const languageId = 'plainCases';
        services.invokeFunction((accessor) => {
            disposables.add(accessor.get(ILanguageService).registerLanguage({ id: languageId }));
        });
        const model = disposables.add(
            instantiateTextModel(services, lines.join('\n'), languageId, {
                tabSize: options.tabSize,
                indentSize: options.tabSize,
                insertSpaces: options.insertSpaces,
                detectIndentation: false,
                trimAutoWhitespace: false,
            }),
        );
        const editor = disposables.add(instantiateTestCodeEditor(services, model, { autoIndent: 'none' }));
        const viewModel = editor.getViewModel();
        viewModel.setHasFocus(true);
        viewModel.setSelections('cases', selections.map(([al, ac, pl, pc]) => new Selection(al, ac, pl, pc)));
        const controller = disposables.add(services.createInstance(SnippetController2, editor));
        // The controller logs the error of edits that overlap, and the model returns the undo edits
        // of edits that touch in the order of the text, which the controller takes for the order of
        // the cursors.
        let unusable = false;
        controller._logService.error = () => {
            unusable = true;
        };
        const pushEditOperations = model.pushEditOperations.bind(model);
        model.pushEditOperations = (before, edits, computer, ...rest) =>
            pushEditOperations(
                before,
                edits,
                computer &&
                    ((inverse) => {
                        const order = inverse.filter((e) => e.identifier).map((e) => e.identifier.major);
                        unusable ||= order.some((major, i) => major !== i);
                        return computer(inverse);
                    }),
                ...rest,
            );
        const start = viewModel.getSelections().map(toArray);

        const insert = (snippet, overwriteBefore, overwriteAfter, adjustWhitespace) => {
            controller.insert(snippet, { overwriteBefore, overwriteAfter, adjustWhitespace });
        };
        const actions = {
            insert,
            select: (al, ac, pl, pc) => editor.setSelection(new Selection(al, ac, pl, pc)),
            selectMany: (selections) => editor.setSelections(selections.map((s) => new Selection(...s))),
            next: () => controller.next(),
            prev: () => controller.prev(),
            leave: () => controller.cancel(true),
            // One keystroke at a time: the events of a call come after all of its characters.
            type: (text) => [...text].forEach((character) => viewModel.type(character, 'keyboard')),
            back: () => CoreEditingCommands.DeleteLeft.runEditorCommand(null, editor, null),
            delete: () => CoreEditingCommands.DeleteRight.runEditorCommand(null, editor, null),
            left: () => CoreNavigationCommands.CursorLeft.runCoreEditorCommand(viewModel, {}),
            right: () => CoreNavigationCommands.CursorRight.runCoreEditorCommand(viewModel, {}),
            selectLeft: () => CoreNavigationCommands.CursorLeftSelect.runCoreEditorCommand(viewModel, {}),
            end: () => CoreNavigationCommands.CursorEnd.runCoreEditorCommand(viewModel, {}),
            complete: (text, overwriteBefore) => insert(SnippetParser.escape(text), overwriteBefore, 0, true),
            undo: () => model.undo(),
            redo: () => model.redo(),
        };

        const steps = [];
        const take = (name, ...args) => {
            const version = model.getVersionId();
            const count = viewModel.getSelections().length;
            const before = viewModel.getSelections().map(toArray).join();
            actions[name](...args);
            unusable ||= (name === 'insert' || name === 'complete') && model.getVersionId() === version;
            // A key that moves nothing still ends an undo step, which is not about snippets.
            unusable ||= navigation.includes(name) && viewModel.getSelections().map(toArray).join() === before;
            // Which way a selection points that two cursors merge into is not about snippets either.
            unusable ||= name === 'selectLeft' && viewModel.getSelections().length < count;
            // The controller means to end a session whose insertion is undone, but it looks while
            // the model still has the version in between, and stays in the snippet until the next
            // event. The cases end the session where the controller means to.
            if (controller.isInSnippet() && model.getAlternativeVersionId() === controller._modelVersionId) {
                controller.cancel();
            }
            const inSnippet = controller.isInSnippet();
            steps.push({
                step: [name, ...args],
                text: model.getValue(),
                selections: viewModel.getSelections().map(toArray),
                inSnippet,
                hasPrevious: inSnippet && !controller._session.isAtFirstPlaceholder,
            });
        };

        if (planned) {
            for (const [name, ...args] of planned) {
                take(name, ...args);
            }
            if (unusable) {
                throw new Error('unusable planned case: ' + JSON.stringify(planned));
            }
            return { selections: start, steps };
        }

        take('insert', template(), chance(0.3) ? between(1, 3) : 0, chance(0.15) ? between(1, 2) : 0, chance(0.85));
        for (let n = between(2, 9); n > 0; n--) {
            const inSnippet = controller.isInSnippet();
            const name = pick(
                inSnippet
                    ? ['next', 'next', 'next', 'next', 'prev', 'prev', 'prev', 'prev', 'prev', 'type', 'type', 'type', 'back', 'back', 'delete', 'left', 'right', 'selectLeft', 'end', 'leave', 'complete', 'undo', 'undo', 'redo', ...(nested ? ['insert', 'insert', 'insert'] : [])]
                    : ['insert', 'type', 'back', 'undo', 'undo', 'redo', 'left'],
            );
            if (name === 'prev' && controller._session.isAtFirstPlaceholder) {
                take('next');
            } else if (name === 'type') {
                take('type', pick(['q', 'qr', 'wxy', '7']));
            } else if (name === 'complete') {
                take('complete', pick(['done', 'a\nb', 'v']), between(0, 2));
            } else if (name === 'insert') {
                take('insert', template(), 0, 0, true);
            } else {
                take(name);
            }
        }
        return unusable ? null : { selections: start, steps };
    } finally {
        disposables.dispose();
    }
}

const cases = [];
while (cases.length < 1500) {
    const options = { tabSize: pick([2, 4, 4, 8]), insertSpaces: chance(0.7) };
    const lines = Array.from({ length: between(1, 3) }, () => pick(lineChoices));
    // Mostly carets, as a completion is accepted at one, and the primary one not always first.
    let selections = selectionsFor(lines).map(([al, ac, pl, pc]) => (chance(0.8) ? [pl, pc, pl, pc] : [al, ac, pl, pc]));
    if (chance(0.4)) {
        selections = selections.slice(0, 1);
    }
    if (selections.length > 1 && chance(0.4)) {
        selections.unshift(...selections.splice(between(1, selections.length - 1), 1));
    }
    const result = run(options, lines, selections);
    if (result) {
        cases.push({ ...options, lines, ...result });
    }
}

const insert = (snippet) => ['insert', snippet, 0, 0, true];
const options = { tabSize: 4, insertSpaces: true };
const plans = [
    [insert('(${1:x}, ${2:y})$0'), insert('[${1:a}, ${2:b}]$0'), ['type', 'q'], ['next'], ['prev'], ['next'], ['type', 'r'], ['next'], ['type', 's'], ['next'], ['next']],
    [insert('${1:x} $1 ${2:tail}$0'), insert('[${1:a}]$0'), ['type', 'z'], ['next'], ['prev'], ['next'], ['next'], ['next']],
    [insert('${1:outer ${2:inner}} ${3:last}$0'), ['next'], insert('(${1:nested})$0'), ['type', 'z'], ['prev'], ['next'], ['next'], ['next'], ['next']],
    [insert('${1:outer ${2:inner}} ${3:last}$0'), insert('(${1:new})$0'), ['next'], ['next'], ['next']],
    [insert('${1:x} ${2:tail}$0'), insert('[${1:a}]$0'), insert('<${1:b}>$0'), ['type', 'z'], ['next'], ['next'], ['prev'], ['next'], ['next'], ['next']],
    ...['word', 'word$0', '${0:word}', '$0word', 'a${0:z}b'].map((snippet) => [insert('${1:x} ${2:tail}$0'), insert(snippet), ['type', 'z'], ['next'], ['prev'], ['next'], ['next']]),
    [insert('${1:x} $1 ${2:tail}$0'), ['select', 1, 5, 1, 9], insert('[${1:a}]$0'), ['next'], ['next']],
    [insert('${1:x} ${2|one,two|}$0'), insert('${1|a,b|}-$0'), ['next'], ['prev'], ['next'], ['next']],
    [insert('${2:${1:x}} ${3:last}$0'), insert('$1'), ['next'], ['next'], ['next']],
    [insert('${2:${1:}} ${3:last}$0'), insert('${1:x}$0'), ['back'], ['next'], ['prev']],
    [insert('${1:x} ${2:y}$0'), insert('[${1:z}]$0'), ['type', 'q'], ['undo'], ['undo'], ['redo'], ['next']],
    [insert('${1:x} $1 ${2:end}$0'), ['selectMany', [[1, 1, 1, 2], [1, 3, 1, 3]]], insert('$0${TM_SELECTED_TEXT:${1:new}}'), ['next'], ['prev'], ['next'], ['next'], ['next']],
    [insert('${1:x} ${2:y}$0'), ...Array.from({ length: 24 }, () => insert('(${1:z})$0')), ['type', 'q'], ...Array.from({ length: 26 }, () => ['next'])],
];
for (const plan of plans) {
    for (const [lines, selections] of [[[''], [[1, 1, 1, 1]]], [['', ''], [[2, 1, 2, 1], [1, 1, 1, 1]]]]) {
        if (plan.some(([name]) => name === 'select' || name === 'selectMany') && selections.length > 1) {
            continue;
        }
        cases.push({ ...options, lines, ...run(options, lines, selections, plan) });
    }
}
while (cases.length < 2000) {
    const options = { tabSize: pick([2, 4, 4, 8]), insertSpaces: chance(0.7) };
    const lines = Array.from({ length: between(1, 3) }, () => pick(lineChoices));
    let selections = selectionsFor(lines).map(([al, ac, pl, pc]) => (chance(0.8) ? [pl, pc, pl, pc] : [al, ac, pl, pc]));
    if (chance(0.4)) {
        selections = selections.slice(0, 1);
    }
    if (selections.length > 1 && chance(0.4)) {
        selections.unshift(...selections.splice(between(1, selections.length - 1), 1));
    }
    const result = run(options, lines, selections, null, true);
    if (result) {
        cases.push({ ...options, lines, ...result });
    }
}

record('generate-snippet-session-cases.mjs', output, {}, cases);
