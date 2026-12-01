// Records what Ctrl+Left and Ctrl+Right do in VS Code, with and without Shift, on random texts and
// with one or two cursors, as tests/core/data/word_motion_cases.json: the commands
// `cursorWordLeft` and `cursorWordEndRight` and their selecting forms, with the default word
// separators. tests/core/editing_test.cpp replays the cases with EditController::move.
//   node scripts/generate-word-motion-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/word_motion_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { USUAL_WORD_SEPARATORS } = await load('editor/common/core/wordHelper.js');
const words = await load('editor/contrib/wordOperations/browser/wordOperations.js');

const { between, chance, pick } = corpus(20261207);

const commands = ['CursorWordLeft', 'CursorWordEndRight', 'CursorWordLeftSelect', 'CursorWordEndRightSelect'];

const letters = ['a', 'b', 'Z', '1', '_', 'é', '漢', '😀', ' '];
const separators = [...USUAL_WORD_SEPARATORS];
const spaces = [' ', '\t'];

// A line of runs of one kind of character each, many of them a single separator.
function line() {
    let text = '';
    for (let run = between(0, 5); run > 0; run--) {
        const kind = pick([letters, letters, separators, spaces]);
        for (let length = chance(0.6) ? 1 : between(2, 4); length > 0; length--) {
            text += pick(kind);
        }
    }
    return text;
}

// The columns of a line where a caret can be, 1-based in UTF-16 units.
function columns(text) {
    const result = [];
    for (let i = 0; i <= text.length; i++) {
        const code = text.charCodeAt(i);
        if (!(code >= 0xdc00 && code <= 0xdfff)) {
            result.push(i + 1);
        }
    }
    return result;
}

const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];
const byPosition = (a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2] || a[3] - b[3];

const cases = [];
for (let n = 0; n < 600; n++) {
    const lines = Array.from({ length: between(1, 4) }, line);
    const disposables = new DisposableStore();
    const services = createCodeEditorServices(disposables);
    const model = disposables.add(instantiateTextModel(services, lines.join('\n'), 'plaintext'));
    const editor = disposables.add(instantiateTestCodeEditor(services, model));
    const place = () => {
        const number = between(1, lines.length);
        return [number, pick(columns(lines[number - 1]))];
    };
    const steps = [];
    for (let step = 0; step < 12; step++) {
        const command = pick(commands);
        const cursors = Array.from({ length: chance(0.25) ? 2 : 1 }, () => {
            const active = place();
            const anchor = command.endsWith('Select') && chance(0.5) ? place() : active;
            return new Selection(...anchor, ...active);
        });
        editor.setSelections(cursors);
        if (editor.getSelections().length !== cursors.length) {
            continue;
        }
        const before = editor.getSelections().map(toArray).sort(byPosition);
        new words[command]().runEditorCommand(null, editor, {});
        // Which way a selection merged from two goes differs in Anvil.
        if (editor.getSelections().length === cursors.length) {
            steps.push({ command, before, after: editor.getSelections().map(toArray).sort(byPosition) });
        }
    }
    cases.push({ lines, steps });
    disposables.dispose();
}

record('generate-word-motion-cases.mjs', output, {}, cases);
