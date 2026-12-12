// Records selections recovered by VS Code's editor after model.applyEdits, including edits at
// selection edges and replacements whose lengths differ in UTF-8 and UTF-16.
//   node scripts/generate-external-edit-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Range } = await load('editor/common/core/range.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');

const cases = [];
function run(text, selections, edits) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const model = disposables.add(instantiateTextModel(services, text));
        const editor = disposables.add(instantiateTestCodeEditor(services, model));
        const viewModel = editor.getViewModel();
        const selection = ([anchor, active]) => {
            const a = model.getPositionAt(anchor);
            const b = model.getPositionAt(active);
            return new Selection(a.lineNumber, a.column, b.lineNumber, b.column);
        };
        viewModel.setSelections('cases', selections.map(selection));
        const primary = viewModel.getLastAddedCursorIndex();
        model.applyEdits(edits.map(([start, end, inserted]) => {
            const a = model.getPositionAt(start);
            const b = model.getPositionAt(end);
            return { range: new Range(a.lineNumber, a.column, b.lineNumber, b.column), text: inserted };
        }));
        cases.push({
            text, selections, primary, edits,
            expectedText: model.getValue(),
            expectedPrimary: viewModel.getLastAddedCursorIndex(),
            expectedSelections: viewModel.getSelections().map((s) => [
                model.getOffsetAt(s.getSelectionStart()), model.getOffsetAt(s.getPosition()),
            ]),
        });
    } finally {
        disposables.dispose();
    }
}

for (const text of ['abcd', 'é😀\nx', 'é😀\r\nx']) {
    const boundaries = [0];
    for (const character of text.match(/\r\n|[\s\S]/gu)) boundaries.push(boundaries.at(-1) + character.length);
    for (const anchor of boundaries) {
        for (const active of boundaries) {
            for (const start of boundaries) {
                for (const end of boundaries.filter((end) => end >= start)) {
                    for (const inserted of ['', 'x', 'yz', 'longer', 'é', '😀', '\n', 'é\n😀']) {
                        run(text, [[anchor, active]], [[start, end, inserted]]);
                    }
                }
            }
        }
    }
}
for (const selections of [[[1, 1], [3, 3]], [[3, 1], [5, 7]], [[7, 5], [1, 3]]]) {
    for (const edits of [
        [[1, 1, 'x'], [1, 1, 'yz']],
        [[1, 3, 'x'], [3, 5, 'yz']],
        [[0, 1, 'é'], [3, 3, '\n'], [5, 8, '😀']],
        [[5, 7, '😀'], [0, 0, 'x']],
        [[1, 7, '']],
    ]) run('abcdefgh', selections, edits);
}
const { between, pick, selectionsFor } = corpus(20261212);
for (let i = 0; i < 500; ++i) {
    const text = 'abé😀\ncd\nxyz';
    const boundaries = [0];
    for (const character of text.match(/\r\n|[\s\S]/gu)) boundaries.push(boundaries.at(-1) + character.length);
    const points = Array.from({ length: 2 * between(2, 5) }, () => pick(boundaries)).sort((a, b) => a - b);
    const edits = [];
    for (let p = 0; p < points.length; p += 2) {
        edits.push([points[p], points[p + 1], pick(['', 'x', 'yz', 'é', '😀', '\n', 'é\n😀'])]);
    }
    const lines = text.split('\n');
    const offset = (line, column) => lines.slice(0, line - 1).reduce((size, text) => size + text.length + 1, 0) + column - 1;
    const selections = selectionsFor(lines).map(([al, ac, pl, pc]) => [offset(al, ac), offset(pl, pc)]);
    if (i % 2) selections.reverse();
    run(text, selections, edits);
}
record('generate-external-edit-cases.mjs', path.join(root, 'tests/core/data/external_edit_cases.json'), {}, cases);
