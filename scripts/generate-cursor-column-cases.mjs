// Records how VS Code counts visible columns (`CursorColumns`), moves a caret up and down
// (`MoveOperations.vertical`) and moves several cursors and selections with Up, Down, Page Up, Page
// Down and Add Cursor Above and Below, as tests/core/data/cursor_column_cases.json.
// tests/core/visible_column_test.cpp checks that Anvil does the same. Columns are zero-based
// UTF-16 code units, and leftover columns are what VS Code keeps for the next move.
//   node scripts/generate-cursor-column-cases.mjs [--check]
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { corpus, load } from './vscode-editor.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const vscodeDir = path.join(root, '.deps', 'vscode');
const output = path.join(root, 'tests/core/data/cursor_column_cases.json');

const { CursorColumns } = await import(path.join(vscodeDir, 'out/vs/editor/common/core/cursorColumns.js'));
const { MoveOperations } = await import(path.join(vscodeDir, 'out/vs/editor/common/cursor/cursorMoveOperations.js'));
const version = JSON.parse(fs.readFileSync(path.join(vscodeDir, 'package.json'), 'utf8')).version;

const pieces = [
    'a', 'b', ' ', ' ', '\t', '\t', '.',
    'é', 'é', '́', // precomposed, combining, a lone combining mark
    '中', '한', 'ア', '、', 'Ａ', '￥', 'ｱ', // wide, and a half-width katakana
    '가', // decomposed Hangul
    '⺀', '⹿', '힯', '豈', '～', '￦', // the ends of the wide ranges
    '😀', '👩‍🚀', '👍🏽', '🇬🇭', '☂', '☂️', '⭐', '𠀀', '𝑥',
    'नि', 'กำ', '‍',
];

let seed = 1;
const random = (n) => {
    seed = (seed * 48271) % 2147483647;
    return seed % n;
};
const randomLine = (length) => Array.from({ length }, () => pieces[random(pieces.length)]).join('');

const boundaries = (line) => {
    const result = [0];
    for (const character of line) {
        result.push(result.at(-1) + character.length);
    }
    return result;
};

const columnCases = [];
const addLine = (line, tabSize) => {
    const columns = boundaries(line);
    const visible = columns.map((column) => CursorColumns.visibleColumnFromColumn(line, column + 1, tabSize));
    const last = CursorColumns.visibleColumnFromColumn(line, line.length + 1, tabSize);
    const targets = [];
    for (let target = 0; target <= last + 2; target++) {
        targets.push(CursorColumns.columnFromVisibleColumn(line, target, tabSize) - 1);
    }
    columnCases.push({ line, tabSize, columns, visible, targets });
};
for (const tabSize of [1, 2, 4, 8]) {
    addLine('', tabSize);
    addLine('\tab\t\tc', tabSize);
    addLine('a\t中\t😀\té\tz', tabSize);
}
for (const piece of pieces) {
    addLine(`x${piece}y${piece}${piece}\tz`, 4);
}
for (let i = 0; i < 300; i++) {
    addLine(randomLine(random(12)), [1, 2, 3, 4, 8][random(5)]);
}

const moveCases = [];
for (let i = 0; i < 400; i++) {
    const tabSize = [2, 4, 8][random(3)];
    const lines = Array.from({ length: 1 + random(5) }, () => randomLine(random(10)));
    const model = {
        getLineCount: () => lines.length,
        getLineContent: (n) => lines[n - 1],
        getLineMinColumn: () => 1,
        getLineMaxColumn: (n) => lines[n - 1].length + 1,
        normalizePosition: (position) => position,
    };
    const config = {
        tabSize,
        columnFromVisibleColumn: (_, n, visible) => CursorColumns.columnFromVisibleColumn(lines[n - 1], visible, tabSize),
    };
    // The arrow keys move on at the first and last line; adding a cursor does not.
    const arrows = i % 2 === 0;
    let line = random(lines.length);
    const starts = boundaries(lines[line]);
    let column = starts[random(starts.length)];
    let leftover = 0;
    const start = [line, column];
    const steps = [];
    const direction = random(2) === 0 ? 1 : -1;
    for (let step = 0; step < 8; step++) {
        const down = arrows ? random(2) === 0 : direction > 0;
        const move = down ? MoveOperations.down : MoveOperations.up;
        const to = move.call(MoveOperations, config, model, line + 1, column + 1, leftover, 1, arrows);
        line = to.lineNumber - 1;
        column = to.column - 1;
        leftover = to.leftoverVisibleColumns;
        steps.push([down ? 1 : 0, line, column]);
    }
    moveCases.push({ lines, tabSize, arrows, start, steps });
}

// Cursors and selections moved by the commands of the editor, one after the other, so that what
// each keeps for the next one shows.
const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { CoreNavigationCommands } = await load('editor/browser/coreCommands.js');
const { InsertCursorAbove, InsertCursorBelow } = await load('editor/contrib/multicursor/browser/multicursor.js');
const picker = corpus(20261208);

// Characters of one code point each, of several widths, tabs and spaces: Left and Right move over
// a grapheme cluster of several in VS Code, which Anvil does not yet (#4).
const simple = ['a', 'b', ' ', ' ', '\t', '\t', '.', 'é', '中', '한', 'ア', '、', 'Ａ', 'ｱ', '⺀', '😀', '☂', '𠀀'];
const simpleLine = (length) => Array.from({ length }, () => picker.pick(simple)).join('');

const commands = [
    'CursorUp', 'CursorUp', 'CursorDown', 'CursorDown', 'CursorUpSelect', 'CursorDownSelect',
    'CursorPageUp', 'CursorPageDown', 'CursorPageUpSelect', 'CursorPageDownSelect',
    'CursorLeft', 'CursorRight', 'CursorEnd', 'InsertCursorAbove', 'InsertCursorBelow',
];
const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];
const byPosition = (a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2] || a[3] - b[3];

const cursorCases = [];
for (let n = 0; n < 400; n++) {
    const tabSize = picker.pick([2, 4, 8]);
    const lines = Array.from({ length: picker.between(2, 7) }, () => simpleLine(picker.between(0, 9)));
    const disposables = new DisposableStore();
    const services = createCodeEditorServices(disposables);
    const model = disposables.add(instantiateTextModel(services, lines.join('\n'), 'plaintext', { tabSize }));
    const editor = disposables.add(instantiateTestCodeEditor(services, model));
    const viewModel = editor.getViewModel();
    const place = () => {
        const line = picker.between(1, lines.length);
        return [line, boundaries(lines[line - 1])[picker.between(0, boundaries(lines[line - 1]).length - 1)] + 1];
    };
    const start = Array.from({ length: picker.chance(0.5) ? 1 : picker.between(2, 3) }, () => {
        const active = place();
        const anchor = picker.chance(0.4) ? place() : active;
        return new Selection(...anchor, ...active);
    });
    editor.setSelections(start);
    const before = editor.getSelections().map(toArray).sort(byPosition);
    const steps = [];
    for (let step = 0; step < 10; step++) {
        const command = picker.pick(commands);
        const pageSize = picker.between(1, 3);
        const count = editor.getSelections().length;
        if (command === 'InsertCursorAbove') {
            new InsertCursorAbove().run(null, editor, {});
        } else if (command === 'InsertCursorBelow') {
            new InsertCursorBelow().run(null, editor, {});
        } else {
            CoreNavigationCommands[command].runCoreEditorCommand(viewModel, { source: 'keyboard', pageSize });
        }
        // Of two cursors that meet, VS Code keeps the one made first, and Anvil, which does not know
        // the order they were made in (#516), the one that comes first in the text. Which way a
        // selection merged from two goes differs too.
        const meeting = command.startsWith('InsertCursor') ? 2 * count : count;
        if (editor.getSelections().length < meeting) {
            break;
        }
        steps.push({ command, pageSize, after: editor.getSelections().map(toArray).sort(byPosition) });
    }
    cursorCases.push({ lines, tabSize, before, steps });
    disposables.dispose();
}

const rows = (cases) => '[\n' + cases.map((c) => '  ' + JSON.stringify(c)).join(',\n') + '\n ]';
const text = `{\n "vscode": ${JSON.stringify(version)},\n "columns": ${rows(columnCases)},\n "moves": ${rows(moveCases)},\n "cursors": ${rows(cursorCases)}\n}\n`;
if (process.argv.includes('--check')) {
    if (fs.readFileSync(output, 'utf8') !== text) {
        console.error(`${output} is out of date`);
        process.exit(1);
    }
} else {
    fs.writeFileSync(output, text);
}
