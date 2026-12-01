// Records where the ranges of VS Code's marker decorations are after edits, as
// tests/core/data/marker_range_cases.json: decorations that do not grow when text is typed at their
// edges, on random texts, put through random edits of a text model. The offsets are those of ASCII
// text, where the model's UTF-16 offsets and the bytes of the core are the same.
// tests/core/diagnostic_marks_test.cpp replays the cases.
//   node scripts/generate-marker-range-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/marker_range_cases.json');

const { createTextModel } = await load('editor/test/common/testTextModel.js');
const { Range } = await load('editor/common/core/range.js');
const { TrackedRangeStickiness } = await load('editor/common/model.js');

const { between, chance, pick } = corpus(502);

const pieces = ['a', 'b', ' ', '\n'];
const text = (length) => Array.from({ length }, () => pick(pieces)).join('');

// Non-overlapping ranges to replace, as offsets in the text before any of them.
function edits(length) {
    const count = chance(0.7) ? 1 : between(2, 3);
    const cuts = Array.from({ length: count * 2 }, () => between(0, length)).sort((a, b) => a - b);
    const result = [];
    for (let i = 0; i < cuts.length; i += 2) {
        const start = cuts[i];
        const end = chance(0.4) ? start : Math.min(cuts[i + 1], start + between(1, 6));
        const inserted = chance(0.3) ? '' : text(between(1, 5));
        if (result.length === 0 || result.at(-1).end < start) {
            result.push({ start, end, inserted });
        }
    }
    return result;
}

const cases = [];
for (let index = 0; index < 600; index++) {
    const before = text(between(0, 24));
    const model = createTextModel(before);
    const range = (start, end) => Range.fromPositions(model.getPositionAt(start), model.getPositionAt(end));
    const ranges = Array.from({ length: 6 }, () => {
        const start = between(0, before.length);
        const end = chance(0.25) ? start : between(start, before.length);
        return [start, end];
    });
    const ids = model.deltaDecorations(
        [],
        ranges.map(([start, end]) => ({
            range: range(start, end),
            options: { description: 'marker', stickiness: TrackedRangeStickiness.NeverGrowsWhenTypingAtEdges },
        })),
    );

    // The changes in the order the model applies them, each to the text the earlier ones left.
    const changes = [];
    const listener = model.onDidChangeContent((event) => {
        for (const change of event.changes) {
            changes.push([change.rangeOffset, change.rangeLength, change.text]);
        }
    });
    model.applyEdits(edits(before.length).map((e) => ({ range: range(e.start, e.end), text: e.inserted })));
    listener.dispose();

    const after = ids.map((id) => {
        const found = model.getDecorationRange(id);
        return [model.getOffsetAt(found.getStartPosition()), model.getOffsetAt(found.getEndPosition())];
    });
    cases.push({ ranges, changes, after });
    model.dispose();
}

record('generate-marker-range-cases.mjs', output, {}, cases);
