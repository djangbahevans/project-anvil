// Records what movements with the keyboard select in VS Code after selections of words and lines,
// as tests/core/data/keyboard_selection_cases.json: random double clicks, triple clicks, clicks
// on line numbers, Shift+clicks and cursor commands on random texts. tests/ui/editor_view_test.cpp
// replays the cases as mouse and key events of EditorView.
//   node scripts/generate-keyboard-selection-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/keyboard_selection_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ViewController } = await load('editor/browser/view/viewController.js');
const { CoreNavigationCommands } = await load('editor/browser/coreCommands.js');
const { CursorWordEndRightSelect, CursorWordStartLeftSelect } = await load(
    'editor/contrib/wordOperations/browser/wordOperations.js',
);

const { between, chance, pick } = corpus(20261206);

const bodies = ['alpha beta', 'gamma', '', '  delta', 'a', 'épsilon ζ', '😀 eta', 'theta, iota kappa', ''];

const moves = [
    'cursorLeft',
    'cursorRight',
    'cursorUp',
    'cursorDown',
    'cursorHome',
    'cursorEnd',
    'cursorTop',
    'cursorBottom',
];
// A movement by words has the same bounds as Anvil's only on words that spaces separate.
const wordMoves = ['cursorWordStartLeftSelect', 'cursorWordEndRightSelect'];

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

        const mouse = (line, column, numbers, shift, alt, count) =>
            controller.dispatchMouse({
                position: new Position(line, column),
                mouseColumn: column,
                startedOnLineNumbers: numbers,
                revealType: 0,
                mouseDownCount: count,
                inSelectionMode: shift,
                altKey: alt,
                ctrlKey: false,
                metaKey: false,
                shiftKey: shift,
                leftButton: true,
                middleButton: false,
                onInjectedText: false,
            });
        const command = (name) => {
            if (name === 'cursorWordStartLeftSelect') {
                new CursorWordStartLeftSelect().runEditorCommand(null, editor, {});
            } else if (name === 'cursorWordEndRightSelect') {
                new CursorWordEndRightSelect().runEditorCommand(null, editor, {});
            } else {
                const key = name[0].toUpperCase() + name.slice(1);
                CoreNavigationCommands[key].runCoreEditorCommand(viewModel, { source: 'keyboard' });
            }
        };

        const plain = lines.every((line) => /^[\p{L}\p{N} ]*$/u.test(line));
        const events = [];
        let clicked = '';
        let movedSeveral = false;
        for (let step = between(3, 14); step > 0; step--) {
            const line = between(1, lines.length);
            const column = pick(columns(lines[line - 1]));
            const several = viewModel.getSelections().length > 1;
            const kind = events.length === 0 ? pick(['double', 'triple', 'number']) : null;
            const type = kind ?? (chance(0.55) ? 'key' : pick(['double', 'triple', 'number', 'shiftClick']));
            const event = { type };
            let merged = false;
            if (type === 'key') {
                let name = pick(plain && chance(0.2) ? wordMoves : moves);
                if (!wordMoves.includes(name) && chance(0.75)) {
                    name += 'Select';
                }
                // With several cursors, Anvil does not keep a column for each on Up and Down.
                if (several && (name.startsWith('cursorUp') || name.startsWith('cursorDown'))) {
                    continue;
                }
                // Without Shift, Up and Down start from an edge of a selection in VS Code and from
                // its active end in Anvil.
                const vertical = name === 'cursorUp' || name === 'cursorDown';
                if (vertical && viewModel.getSelections().some((s) => !s.isEmpty())) {
                    continue;
                }
                const lineOfCursors = () => viewModel.getSelections().map((s) => s.positionLineNumber).join();
                const linesBefore = lineOfCursors();
                movedSeveral = several || (movedSeveral && viewModel.getSelections().length > 1);
                const cursorsBefore = viewModel.getSelections().length;
                command(name);
                // Which way a selection merged by a movement goes differs in Anvil.
                if (viewModel.getSelections().length < cursorsBefore) {
                    return events;
                }
                // At a line break, VS Code goes on to a word and Anvil stops.
                if (wordMoves.includes(name) && lineOfCursors() !== linesBefore) {
                    return events;
                }
                event.command = name;
            } else {
                const numbers = type === 'number';
                const place = `${numbers} ${line} ${numbers ? 1 : column}`;
                // A click where the last one was can count as one more of it.
                if (place === clicked) {
                    continue;
                }
                // With several cursors, Shift extends the first of them in VS Code and the one
                // added last in Anvil.
                if (type === 'shiftClick' && several) {
                    continue;
                }
                event.line = line;
                event.column = numbers ? 1 : column;
                // Once several cursors have moved, Anvil no longer knows which of them was added
                // before which, so removing one can leave another primary than in VS Code.
                movedSeveral &&= several;
                event.alt = (type === 'double' || type === 'triple') && chance(0.3) && !movedSeveral;
                // Of two selections that touch where the click is, VS Code removes the one made
                // first, and Anvil the one that comes first in the text.
                const position = new Position(line, column);
                if (event.alt && viewModel.getSelections().filter((s) => s.containsPosition(position)).length > 1) {
                    continue;
                }
                clicked = place;
                const clicks = type === 'double' ? 2 : type === 'triple' ? 3 : 1;
                for (let count = 1; count <= clicks; count++) {
                    const cursors = viewModel.getSelections().length;
                    mouse(line, event.column, numbers, type === 'shiftClick', event.alt, count);
                    merged ||= count > 1 && viewModel.getSelections().length < cursors;
                }
            }
            const before = events.length === 0 ? 1 : events[events.length - 1].selections.length;
            event.selections = selections();
            events.push(event);
            // After cursors merge, what VS Code keeps goes by which of them was made first.
            if (merged || (type !== 'key' && before > 1 && event.selections.length < before)) {
                return events;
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

record('generate-keyboard-selection-cases.mjs', output, {}, cases);
