// Records where Go to Bracket takes a caret in VS Code, as tests/core/data/bracket_cases.json: for
// every place of random lines of brackets, strings with escapes and right-to-left text, tokenized
// by a rule of the script. A bracket in a string is not one. tests/core/editing_test.cpp replays
// the cases with the same tokens as highlighter spans.
//   node scripts/generate-bracket-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';
import { columns, pieces, registerTokenizedLanguage, shown, tokensOf } from './vscode-tokens.mjs';

const output = path.join(root, 'tests/core/data/bracket_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { BracketMatchingController } = await load('editor/contrib/bracketMatching/browser/bracketMatching.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');

const { between, chance, pick } = corpus(20261210);

function run(lines) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const languageId = registerTokenizedLanguage(services, disposables);
        const model = disposables.add(instantiateTextModel(services, lines.join('\n'), languageId));
        model.tokenization.forceTokenization(model.getLineCount());
        const editor = disposables.add(instantiateTestCodeEditor(services, model));
        const controller = disposables.add(services.createInstance(BracketMatchingController, editor));
        const jumps = [];
        for (let line = 1; line <= lines.length; line++) {
            for (const column of columns(lines[line - 1])) {
                editor.setSelection(new Selection(line, column, line, column));
                controller.jumpToBracket();
                const to = editor.getSelection();
                jumps.push([line, column, to.positionLineNumber, to.positionColumn]);
            }
        }
        return jumps;
    } finally {
        disposables.dispose();
    }
}

const cases = [];
while (cases.length < 400) {
    const lines = Array.from({ length: between(1, 3) }, () =>
        Array.from({ length: between(1, 8) }, () => pick(pieces)).join(chance(0.3) ? ' ' : ''),
    );
    const spans = lines.map((line) =>
        tokensOf(line)
            .filter(shown)
            .map((token) => [token.begin, token.end, token.kind]),
    );
    cases.push({ lines, spans, jumps: run(lines) });
}

record('generate-bracket-cases.mjs', output, {}, cases);
