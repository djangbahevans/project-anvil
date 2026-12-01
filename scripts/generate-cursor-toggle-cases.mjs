// Records what clicks, up to five in a row, and drags select in VS Code, plain, with Shift and
// with the multi-cursor modifier, and which cursor is the one added last, as
// tests/core/data/cursor_toggle_cases.json: random gestures, cursor movements and typing on
// random texts, put through the view controller of the editor. tests/ui/editor_view_test.cpp
// replays the cases as mouse and key events of EditorView.
//   node scripts/generate-cursor-toggle-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/cursor_toggle_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ViewController } = await load('editor/browser/view/viewController.js');
const { CoreNavigationCommands } = await load('editor/browser/coreCommands.js');

const { between, chance, pick } = corpus(20261205);

const moves = ['cursorLeft', 'cursorRight', 'cursorHome', 'cursorEnd'];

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
        const byteOffset = (line, column) =>
            Buffer.byteLength(model.getValueInRange({ startLineNumber: 1, startColumn: 1, endLineNumber: line, endColumn: column }));
        const primary = () => toArray(viewModel.getSelections()[viewModel.getLastAddedCursorIndex()]);

        const anyPlace = () => {
            const line = between(1, model.getLineCount());
            return [line, pick(columns(model.getLineContent(line)))];
        };
        // Mostly a place in or at an end of a selection, which is what a click can remove.
        const place = () => {
            if (chance(0.5)) {
                return anyPlace();
            }
            const selection = pick(viewModel.getSelections());
            const places = [];
            for (let line = selection.startLineNumber; line <= selection.endLineNumber; line++) {
                for (const column of columns(model.getLineContent(line))) {
                    if (selection.containsPosition(new Position(line, column))) {
                        places.push([line, column]);
                    }
                }
            }
            return pick(places);
        };

        const events = [];
        let doubleClicked = -1;
        for (let gesture = between(3, 12); gesture > 0; gesture--) {
            if (viewModel.getSelections().length > 1 && chance(0.25)) {
                const cursors = viewModel.getSelections().length;
                const typed = chance(0.3);
                if (typed) {
                    editor.trigger('keyboard', 'type', { text: 'x' });
                } else {
                    const command = pick(moves);
                    CoreNavigationCommands[command[0].toUpperCase() + command.slice(1)].runCoreEditorCommand(viewModel, {
                        source: 'keyboard',
                    });
                    // When cursors merge, VS Code takes another as the one added last than Anvil
                    // does where the merged selections are the same, and goes the other way round
                    // where they differ.
                    const merged = viewModel.getSelections().length < cursors;
                    events.push({ command, selections: selections(), primary: merged ? null : primary() });
                    if (merged) {
                        return events;
                    }
                    continue;
                }
                events.push({ command: 'type', selections: selections(), primary: primary() });
                continue;
            }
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
            // A press where the last double or triple click was can count as one more of it, also
            // where typing has moved the text under it, because Anvil goes by the offset.
            const pressedAt = byteOffset(first[0], first[1]);
            if (pressedAt === doubleClicked) {
                continue;
            }
            // Of two selections that touch where the click is, VS Code removes the one made
            // first, and Anvil the one that comes first in the text.
            const clicked = new Position(first[0], first[1]);
            if (alt && viewModel.getSelections().filter((s) => s.containsPosition(clicked)).length > 1) {
                continue;
            }
            doubleClicked = clicks > 1 ? pressedAt : -1;
            const steps = [];
            for (let count = 1; count <= clicks; count++) {
                steps.push({ count, drag: false });
            }
            for (let index = 0; index < drags; index++) {
                steps.push({ count: clicks, drag: true });
            }
            for (const { count, drag } of steps) {
                const [line, column] = drag ? anyPlace() : first;
                const cursors = viewModel.getSelections().length;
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
                const merged = viewModel.getSelections().length < cursors;
                events.push({
                    drag, count, line, column, alt, shift,
                    selections: selections(),
                    primary: merged ? null : primary(),
                });
                // After cursors merge, VS Code forgets what a selection of words or lines started
                // with, and Anvil does not.
                if (merged && !(count === 1 && !drag)) {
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
