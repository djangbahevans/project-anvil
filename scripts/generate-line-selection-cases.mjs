// Records what clicks and drags on the line numbers, and those on the text that follow them, select
// in VS Code, as tests/core/data/line_selection_cases.json: random gestures on random texts, put
// through the view controller of the editor, which decides by the modifiers and the click count.
// tests/ui/editor_view_test.cpp replays the cases as mouse events of EditorView.
//   node scripts/generate-line-selection-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/line_selection_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ViewController } = await load('editor/browser/view/viewController.js');

const { between, chance, pick } = corpus(20261201);

const bodies = ['alpha beta', 'gamma', '', '  delta', 'a', 'épsilon ζ', '😀 eta', 'theta, iota kappa', ''];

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

// With several cursors, VS Code drops the oldest one that holds the end of the clicked line, which
// can be one of the line below; Anvil drops one that covers the line. The two agree when no cursor
// does either, or when one alone does both.
function ambiguousToggle(model, viewModel, line) {
    const selections = viewModel.getSelections();
    if (selections.length < 2) {
        return false;
    }
    const start = new Position(line, 1);
    const end =
        line < model.getLineCount() ? new Position(line + 1, 1) : new Position(line, model.getLineMaxColumn(line));
    const holding = selections.filter((s) => s.containsPosition(end));
    const covering = selections.filter((s) => s.containsPosition(start) && s.containsPosition(end));
    return holding.length + covering.length > 0 && !(holding.length === 1 && covering.length === 1 && holding[0] === covering[0]);
}

const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];
const byPosition = (a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2] || a[3] - b[3];

function run(lines, gestures) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const model = disposables.add(instantiateTextModel(services, lines.join('\n'), 'plaintext'));
        const editor = disposables.add(instantiateTestCodeEditor(services, model));
        const viewModel = editor.getViewModel();
        viewModel.setHasFocus(true);
        const controller = new ViewController(editor._configuration, viewModel, {}, {});
        const selections = () => viewModel.getSelections().map(toArray).sort(byPosition);

        const events = [];
        let tripleClicked = '';
        for (const gesture of gestures()) {
            const { numbers, shift, alt, count } = gesture;
            // A shift click or a drag without the modifier goes by the first of several cursors in
            // VS Code and by the last one in Anvil.
            if (shift && !alt && viewModel.getSelections().length > 1) {
                continue;
            }
            if (numbers && alt && !shift && ambiguousToggle(model, viewModel, gesture.places[0][0])) {
                continue;
            }
            // A press in the text where the last triple click was can count as its fourth click. A
            // press on a line number ends the count.
            if (!numbers && gesture.places[0].join() === tripleClicked) {
                continue;
            }
            tripleClicked = count === 3 ? gesture.places[0].join() : '';
            for (const [index, [line, column]] of gesture.places.entries()) {
                const before = viewModel.getSelections().length;
                const dispatch = (mouseDownCount) =>
                    controller.dispatchMouse({
                        position: new Position(line, column),
                        mouseColumn: column,
                        startedOnLineNumbers: numbers,
                        revealType: 0,
                        mouseDownCount,
                        inSelectionMode: index > 0 || shift,
                        altKey: alt,
                        ctrlKey: false,
                        metaKey: false,
                        shiftKey: shift,
                        leftButton: true,
                        middleButton: false,
                        onInjectedText: false,
                    });
                // A third click comes after the first and the second.
                if (index === 0 && count === 3) {
                    dispatch(1);
                    dispatch(2);
                }
                dispatch(count);
                events.push({
                    drag: index > 0,
                    line,
                    column,
                    numbers,
                    shift,
                    alt,
                    count,
                    selections: selections(),
                });
                // After cursors merge, what VS Code does next goes by which of them was made
                // first, and how: it can drag another cursor than the merged one, or no longer
                // extend by lines. Anvil goes by the merged selection, so the case ends here.
                const after = viewModel.getSelections().length;
                if (alt && (index > 0 || shift ? after < before : after === before)) {
                    return events;
                }
            }
        }
        return events;
    } finally {
        disposables.dispose();
    }
}

const cases = [];
for (let n = 0; n < 900; n++) {
    const lines = Array.from({ length: between(1, 8) }, () => pick(bodies));
    const place = (numbers) => {
        const line = between(1, lines.length);
        return [line, numbers ? 1 : pick(columns(lines[line - 1]))];
    };
    const gestures = () =>
        Array.from({ length: between(1, 6) }, () => {
            const numbers = chance(0.65);
            const shift = chance(0.3);
            const alt = numbers && chance(0.25);
            const count = !numbers && !shift && chance(0.25) ? 3 : 1;
            const drags = chance(0.4) ? between(1, 3) : 0;
            return { numbers, shift, alt, count, places: Array.from({ length: drags + 1 }, () => place(numbers)) };
        });
    cases.push({ lines, events: run(lines, gestures) });
}

record('generate-line-selection-cases.mjs', output, {}, cases);
