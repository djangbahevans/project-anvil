// Records what a double click selects at every place of random lines in VS Code, as
// tests/core/data/word_cases.json: `WordOperations.word` of the editor with its default word
// separators. tests/core/editing_test.cpp replays the cases with
// EditController::select_word_at.
//   node scripts/generate-word-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/word_cases.json');

const { Position } = await load('editor/common/core/position.js');
const { USUAL_WORD_SEPARATORS } = await load('editor/common/core/wordHelper.js');
const { WordOperations } = await load('editor/common/cursor/cursorWordOperations.js');

const { between, chance, pick } = corpus(20261204);

const letters = ['a', 'b', 'Z', '1', '_', 'é', 'ζ', '漢', '😀', ' '];
const separators = [...USUAL_WORD_SEPARATORS];
const spaces = [' ', '\t'];

// A line of runs of one kind of character each, so that words and gaps of several characters are
// common.
function line() {
    let text = '';
    for (let run = between(0, 5); run > 0; run--) {
        const kind = pick([letters, letters, separators, spaces]);
        for (let length = chance(0.5) ? 1 : between(2, 4); length > 0; length--) {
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

const config = { wordSeparators: USUAL_WORD_SEPARATORS, wordSegmenterLocales: [] };

const cases = [];
for (let n = 0; n < 1500; n++) {
    const text = line();
    const model = { getLineContent: () => text, getLineMaxColumn: () => text.length + 1 };
    const words = columns(text).map((column) => {
        const state = WordOperations.word(config, model, null, false, new Position(1, column));
        return [column, state.selection.startColumn, state.selection.endColumn];
    });
    cases.push({ line: text, words });
}

record('generate-word-cases.mjs', output, {}, cases);
