// Records what VS Code's suggestion scorer and completion model return for generated words,
// queries and suggestion lists, as tests/core/data/suggestion_cases.json. The tests
// tests/core/fuzzy_score_test.cpp and tests/core/suggestion_filter_test.cpp replay the cases against
// core/fuzzy_score.cpp and core/suggestion_filter.cpp, so the port stays faithful.
// The code is loaded from the pinned VS Code checkout, so the file changes when that is upgraded.
//   node scripts/generate-suggestion-cases.mjs [--check]
import fs from 'node:fs';
import path from 'node:path';
import { load, root, version } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/suggestion_cases.json');

const filters = await load('base/common/filters.js');
const { CompletionModel, LineContext } = await load('editor/contrib/suggest/browser/completionModel.js');
const { CompletionItem, getSuggestionComparator } = await load('editor/contrib/suggest/browser/suggest.js');
const { WordDistance } = await load('editor/contrib/suggest/browser/wordDistance.js');

const { CompletionItemKind } = await load('editor/common/languages.js');
const { SnippetSortOrder } = await load('editor/contrib/suggest/browser/suggest.js');
const snippetKind = CompletionItemKind.Snippet;
const snippetSortOrder = { top: SnippetSortOrder.Top, mixed: SnippetSortOrder.Inline, bottom: SnippetSortOrder.Bottom };

let seed = 0x2545f491;
function random() {
    seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
const pick = (list) => list[Math.floor(random() * list.length)];
const chance = (p) => random() < p;
const between = (low, high) => low + Math.floor(random() * (high - low + 1));
// Cuts by code points: the cases are JSON of UTF-8 text, which has no half of a surrogate pair.
const head = (text, count) => [...text].slice(0, count).join('');
// Upper case for ASCII letters only, as the port folds case.
const upper = (text) => text.replace(/[a-z]+/g, (letters) => letters.toUpperCase());
const tail = (text, from) => [...text].slice(from).join('');

// Case is folded for ASCII only in the port, so the corpus has no non-ASCII letter that has another
// case. Characters without case (accents on lower-case letters, CJK, emoji) are included.
const tokens = [
    'get', 'set', 'Set', 'value', 'Value', 'HTTP', 'Server', 'item', 'Item', 'list', 'List', 'x', 'id',
    'Id', 'console', 'Console', 'log', 'parse', 'JSON', 'foo', 'Foo', 'bar', 'Baz', 'a', 'b', 'test',
    'Test', 'string', 'String', 'length', 'to', 'To', 'array', 'Array', 'for', 'Each', 'map', 'Map',
    'open', 'Open', 'file', 'File', 'close', 'read', 'write', 'name', 'Name', 'type', 'Type', 'node',
    'Node', 'child', 'Children', 'on', 'Click', 'handle', 'Event', 'URL', 'xml', 'Http', 'is', 'Is',
    'cafe', 'café', '検索', 'z9', '2d', '3D', 'ñ',
];
const glue = ['', '', '', '_', '-', '.', ' ', '/', '::', '$', '\t'];

function generateWord() {
    const count = between(1, 5);
    const style = between(0, 5);
    let parts = Array.from({ length: count }, () => pick(tokens));
    if (style === 0) {
        parts = parts.map((p) => p.toLowerCase());
    } else if (style === 1) {
        parts = parts.map((p) => upper(p[0]) + p.slice(1));
    } else if (style === 2) {
        parts = parts.map(upper);
    }
    let word = '';
    const separator = pick(glue);
    for (const part of parts) {
        word += (word && chance(0.8) ? separator : '') + part;
    }
    if (chance(0.1)) {
        word += pick(['()', '(x)', '<T>', '[]', '{}', '"s"', "'c'", '()=>{}']);
    }
    if (chance(0.05)) {
        word = '🔍' + word;
    }
    if (chance(0.03)) {
        word = word.repeat(between(15, 40));
    }
    return word;
}

function generateQuery(word) {
    const kind = between(0, 6);
    const chars = [...word.toLowerCase()];
    if (kind === 0) {
        return head(word, between(1, Math.min([...word].length, 6)));
    }
    if (kind === 1 || kind === 2) {
        const picked = chars.filter(() => chance(0.35));
        if (picked.length === 0) {
            picked.push(chars[0]);
        }
        let query = picked.join('');
        if (kind === 2) {
            query = [...query].map((c) => (chance(0.3) ? upper(c) : c)).join('');
        }
        return query;
    }
    if (kind === 3) {
        const start = between(0, Math.max(0, chars.length - 1));
        return chars.slice(start, start + between(1, 5)).join('');
    }
    if (kind === 4) {
        const query = [...head(word, between(3, 8))];
        const at = between(0, Math.max(0, query.length - 2));
        [query[at], query[at + 1]] = [query[at + 1], query[at]];
        return query.join('');
    }
    if (kind === 5) {
        return head(generateWord(), between(1, 5));
    }
    return pick(['c', 'co', 'con', 'cno', 'log', 'gt', 'sT', 'ls', 'a', 'x', 'fe', 'xyz', 'toS', ' ', 'a b']);
}

const scoreCases = [];
const variants = {
    score: (p, pl, ps, w, wl) => filters.fuzzyScore(p, pl, ps, w, wl, 0),
    weak: (p, pl, ps, w, wl) => filters.fuzzyScore(p, pl, ps, w, wl, 0, { firstMatchCanBeWeak: true, boostFullMatch: true }),
    noBoost: (p, pl, ps, w, wl) => filters.fuzzyScore(p, pl, ps, w, wl, 0, { firstMatchCanBeWeak: false, boostFullMatch: false }),
    graceful: (p, pl, ps, w, wl) => filters.fuzzyScoreGraceful(p, pl, ps, w, wl, 0),
    aggressive: (p, pl, ps, w, wl) => filters.fuzzyScoreGracefulAggressive(p, pl, ps, w, wl, 0),
    aggressiveWeak: (p, pl, ps, w, wl) =>
        filters.fuzzyScoreGracefulAggressive(p, pl, ps, w, wl, 0, { firstMatchCanBeWeak: true, boostFullMatch: true }),
    any: (p, pl, ps, w, wl) => filters.anyScore(p, pl, ps, w, wl, 0),
};
const variantNames = Object.keys(variants);

function scoreCase(pattern, word, patternStart, variant) {
    const result = variants[variant](pattern, pattern.toLowerCase(), patternStart, word, word.toLowerCase());
    // Cases that match are all kept; a fifth of the others are kept too, to keep the file small.
    if (result === undefined || result[0] === 0 && result.length === 2) {
        if (!chance(0.2)) {
            return;
        }
    }
    scoreCases.push([pattern, word, patternStart, variant, result ?? null]);
}

const fixedWords = [
    'Console', 'console.log', 'fooBarBaz', 'foo_bar_baz', 'HTTPServer', 'getHTTPServer',
    'NullPointerException', 'toString', 'ab', 'aaaa', 'abcabc', 'xyz.abc', '_private', 'a-b-c',
    'with space', 'tab\there', 'x'.repeat(130), 'ab'.repeat(70), 'Abc'.repeat(50),
];
const fixedPatterns = ['c', 'co', 'cno', 'con', 'fbb', 'FBB', 'fbz', 'hs', 'gHS', 'npe', 'tS', 'a', 'aa',
    'aaa', 'ba', 'abc', 'abcabc', '_p', 'ws', 'th', 'x'.repeat(130), 'ab'.repeat(70), 'Abc'.repeat(40),
    'zzz', 'cnso', 'conso'];
for (const word of fixedWords) {
    for (const pattern of fixedPatterns) {
        for (const variant of variantNames) {
            scoreCase(pattern, word, 0, variant);
        }
    }
}
for (let i = 0; i < 300; i++) {
    const word = generateWord();
    for (let k = 0; k < 3; k++) {
        const pattern = generateQuery(word);
        const patternStart = chance(0.8) ? 0 : between(0, 2);
        for (const variant of variantNames) {
            scoreCase(pattern, word, patternStart, variant);
        }
    }
}

// Suggestion lists, and the text typed over them.
const identifiers = [
    'console', 'Console', 'consoleLog', 'constructor', 'const', 'continue', 'toString', 'toLocaleString',
    'valueOf', 'hasOwnProperty', 'getElementById', 'getElementsByClassName', 'querySelector', 'addEventListener',
    'forEach', 'filter', 'find', 'findIndex', 'map', 'Map', 'Set', 'Symbol', 'String', 'Number', 'Array',
    'Object', 'JSON', 'JSON.parse', 'parseInt', 'parseFloat', 'setTimeout', 'setInterval', 'clearTimeout',
    'document', 'window', 'process', 'require', 'module', 'exports', 'import', 'export', 'function',
    'class', 'extends', 'return', 'if', 'else', 'for', 'while', 'switch', 'case', 'default', 'try', 'catch',
    'std::string', 'std::vector', 'push_back', 'emplace_back', 'size_t', 'nullptr', 'static_cast',
    'HTTPServer', 'XMLHttpRequest', 'fooBarBaz', 'foo_bar_baz', 'my-element', 'main_window', 'MainWindow',
    'if (x) {}', 'for loop', 'a', 'b', 'ab', 'x', 'café', '検索', 'wrapper.cpp', 'a b c', 'cno', 'conso', 'icon',
];
const kinds = [0, 1, 2, 3, 4, 5, 6, 7, 9, 12, 14, 15, 17, 18, 20, 25, snippetKind];

function makeItem(label, rangeStart) {
    const item = { label, kind: pick(kinds), rangeStart };
    if (chance(0.3)) {
        item.filterText = chance(0.5) ? upper(label) : pick([label + 'x', '.' + label, 'x' + label, '', tail(label, 1)]);
    }
    if (chance(0.5)) {
        item.sortText = pick(['0', '1', '2', '3', '00', '9', label, label.toLowerCase(), 'a' + label]);
    }
    if (chance(0.1)) {
        item.preselect = true;
    }
    return item;
}

function runModel(spec) {
    // Items as suggest.ts creates them, in its order, with the index of each in the list.
    const position = { lineNumber: 1, column: spec.cursor + 1 };
    const built = spec.items.map((item, index) => {
        const completion = {
            label: item.label,
            kind: item.kind,
            insertText: item.label,
            range: { startLineNumber: 1, startColumn: item.rangeStart + 1, endLineNumber: 1, endColumn: spec.cursor + 1 },
            sortText: item.sortText || item.label,
            filterText: item.filterText,
            preselect: item.preselect,
        };
        const entry = new CompletionItem(position, completion, { suggestions: [], incomplete: false }, {});
        entry.indexInSpec = index;
        return entry;
    });
    built.sort(getSuggestionComparator(snippetSortOrder[spec.snippets]));
    const model = new CompletionModel(
        built, position.column, new LineContext(spec.steps[0], 0), WordDistance.None,
        { filterGraceful: spec.graceful }, { mixed: 'inline', top: 'top', bottom: 'bottom' }[spec.snippets],
        { boostFullMatch: true, firstMatchCanBeWeak: !spec.matchOnWordStartOnly },
    );
    spec.results = [];
    spec.preselected = [];
    for (const line of spec.steps) {
        const characters = [...line].reduce((count, ch) => count + ch.length, 0);
        model.lineContext = new LineContext(line, characters - spec.cursor);
        const items = model.items;
        spec.results.push(items.map((item) => [item.indexInSpec, ...item.score]));
        spec.preselected.push(items.length === 0 ? 0 : preselect(items));
    }
    return spec;
}

// Memory.select of suggestMemory.ts, which is where the preselected suggestion is chosen.
function preselect(items) {
    const top = items[0].score[0];
    for (let i = 0; i < items.length; i++) {
        if (items[i].score[0] !== top) {
            break;
        }
        if (items[i].completion.preselect) {
            return i;
        }
    }
    return 0;
}

const prefixes = ['', 'foo.', 'x = ', '  ', 'return ', 'std::', 'a.b.'];
function generateModel(itemCount, steps) {
    const prefix = pick(prefixes);
    const typedBefore = chance(0.3) ? head(generateWord(), between(1, 3)) : '';
    const cursor = prefix.length + typedBefore.length;
    const rangeStart = prefix.length;
    const items = [];
    const seenLabels = new Set();
    while (items.length < itemCount) {
        const label = chance(0.85) ? pick(identifiers) : generateWord();
        if (!seenLabels.has(label) || chance(0.1)) {
            seenLabels.add(label);
            items.push(makeItem(label, chance(0.05) ? Math.max(0, rangeStart - 1) : rangeStart));
        }
    }
    // The text typed over the suggestions: it grows, then shrinks, then is replaced.
    const target = pick(items).label;
    const typed = [...(chance(0.7) ? generateQuery(target) : head(generateWord(), 4))];
    const lines = [prefix + typedBefore];
    for (let i = 1; i <= typed.length && lines.length <= steps; i++) {
        lines.push(prefix + typedBefore + typed.slice(0, i).join(''));
    }
    if (chance(0.5) && lines.length > 2) {
        lines.push(lines[lines.length - 3]);
    }
    if (chance(0.3)) {
        lines.push(prefix + head(generateWord(), 3));
    }
    if (chance(0.2)) {
        // The cursor left the text that the suggestions replace.
        lines.push(prefix.slice(0, Math.max(0, prefix.length - 2)));
    }
    return {
        cursor,
        items,
        snippets: pick(['mixed', 'top', 'bottom']),
        graceful: chance(0.7),
        matchOnWordStartOnly: chance(0.7),
        steps: lines,
    };
}

const modelCases = [];
for (let i = 0; i < 160; i++) {
    modelCases.push(runModel(generateModel(between(1, 40), between(1, 7))));
}
// More suggestions than the limit above which VS Code stops tolerating typos.
{
    const items = [];
    for (let i = 0; i < 2000; i++) {
        items.push(makeItem(`item${i}`, 0));
    }
    for (const label of ['console', 'constructor', 'conso', 'icon', 'Console', 'cno', 'continue']) {
        items.push(makeItem(label, 0));
    }
    modelCases.push(runModel({
        cursor: 0, items, snippets: 'mixed', graceful: true, matchOnWordStartOnly: true,
        steps: ['', 'c', 'co', 'cno', 'con'],
    }));
    modelCases.push(runModel({
        cursor: 0, items: items.slice(2000), snippets: 'mixed', graceful: true, matchOnWordStartOnly: true,
        steps: ['', 'c', 'co', 'cno', 'con'],
    }));
}

const text = [
    '{',
    `"vscode":${JSON.stringify(version)},`,
    `"snippetKind":${snippetKind},`,
    '"scores":[',
    scoreCases.map((c) => JSON.stringify(c)).join(',\n'),
    '],',
    '"models":[',
    modelCases.map((c) => JSON.stringify(c)).join(',\n'),
    ']}',
    '',
].join('\n');
if (process.argv.includes('--check')) {
    if (!fs.existsSync(output) || fs.readFileSync(output, 'utf8') !== text) {
        console.error(`${path.relative(root, output)} is out of date; run node scripts/generate-suggestion-cases.mjs`);
        process.exit(1);
    }
} else {
    fs.writeFileSync(output, text);
    console.log(`wrote ${path.relative(root, output)}: ${scoreCases.length} scores, ${modelCases.length} models (VS Code ${version})`);
}
