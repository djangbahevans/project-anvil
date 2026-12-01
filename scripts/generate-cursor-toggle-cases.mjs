// Records what clicks, up to five in a row, and drags select in VS Code, plain, with Shift and
// with the multi-cursor modifier, as tests/core/data/cursor_toggle_cases.json: random
// gestures on random texts, put through the view controller of the editor. tests/ui/editor_view_test.cpp replays the cases as mouse events of
// EditorView.
//   node scripts/generate-cursor-toggle-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/cursor_toggle_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ViewController } = await load('editor/browser/view/viewController.js');

const { between, chance, pick } = corpus(20261205);

const bodies = [
    'alpha beta',
    'gamma',
    '',
    '  delta',
    'a',
    'épsilon ζ',
    '😀 eta',
    'theta, iota kappa',
    '',
    'mu(nu).xi',
    'a  => !b ',
];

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

function run(lines) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const model = disposables.add(instantiateTextModel(services, lines.join('\n'), 'plaintext'));
        // Anvil does not select the content of brackets and quotes on a double click beside one.
        const options = { doubleClickSelectsBlock: false };
        const editor = disposables.add(instantiateTestCodeEditor(services, model, options));
        const viewModel = editor.getViewModel();
        viewModel.setHasFocus(true);
        const controller = new ViewController(editor._configuration, viewModel, {}, {});
        const selections = () => viewModel.getSelections().map(toArray).sort(byPosition);

        const anyPlace = () => {
            const line = between(1, lines.length);
            return [line, pick(columns(lines[line - 1]))];
        };
        // Mostly a place in or at an end of a selection, which is what a click can remove.
        const place = () => {
            if (chance(0.5)) {
                return anyPlace();
            }
            const selection = pick(viewModel.getSelections());
            const places = [];
            for (let line = selection.startLineNumber; line <= selection.endLineNumber; line++) {
                for (const column of columns(lines[line - 1])) {
                    if (selection.containsPosition(new Position(line, column))) {
                        places.push([line, column]);
                    }
                }
            }
            return pick(places);
        };

        const events = [];
        let doubleClicked = '';
        for (let gesture = between(3, 12); gesture > 0; gesture--) {
            const alt = chance(0.75);
            // How many clicks the gesture is, of which a drag follows the last.
            const shift = !alt && chance(0.4);
            const clicks = chance(0.35) ? between(2, 5) : 1;
            const drags = chance(alt ? 0.35 : 0.5) ? between(1, 3) : 0;
            const first = alt && clicks === 1 ? place() : anyPlace();
            // With several cursors, Shift extends the first of them in VS Code and the one added
            // last in Anvil.
            if (shift && viewModel.getSelections().length > 1) {
                continue;
            }
            // A press where the last double or triple click was can count as one more of it.
            if (first.join() === doubleClicked) {
                continue;
            }
            // Of two selections that touch where the click is, VS Code removes the one made
            // first, and Anvil the one that comes first in the text.
            const clicked = new Position(first[0], first[1]);
            if (alt && viewModel.getSelections().filter((s) => s.containsPosition(clicked)).length > 1) {
                continue;
            }
            doubleClicked = clicks > 1 ? first.join() : '';
            const steps = [];
            for (let count = 1; count <= clicks; count++) {
                steps.push({ count, drag: false });
            }
            for (let index = 0; index < drags; index++) {
                steps.push({ count: clicks, drag: true });
            }
            for (const { count, drag } of steps) {
                const [line, column] = drag ? anyPlace() : first;
                const before = viewModel.getSelections().length;
                controller.dispatchMouse({
                    position: new Position(line, column),
                    mouseColumn: column,
                    startedOnLineNumbers: false,
                    revealType: 0,
                    mouseDownCount: count,
                    inSelectionMode: drag || shift,
                    altKey: alt,
                    ctrlKey: false,
                    metaKey: false,
                    shiftKey: shift,
                    leftButton: true,
                    middleButton: false,
                    onInjectedText: false,
                });
                events.push({ drag, count, line, column, alt, shift, selections: selections() });
                // After cursors merge, which of them VS Code takes for the one added last, or
                // removes first, goes by which was made first. Anvil goes by the merged
                // selection, so the case ends here.
                const after = viewModel.getSelections().length;
                const adds = count === 1 && !drag;
                if (alt && count < 4 && before > 1 && (adds ? after === before : after < before)) {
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
    const lines = Array.from({ length: between(1, 6) }, () => pick(bodies));
    cases.push({ lines, events: run(lines) });
}

record('generate-cursor-toggle-cases.mjs', output, {}, cases);
