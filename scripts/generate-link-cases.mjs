// Records the addresses that VS Code's link computer finds in random lines, as
// tests/core/data/link_cases.json: lines made of addresses in several cases and schemes, brackets,
// quotes, punctuation and ideographic characters. tests/core/links_test.cpp replays the cases with
// core::links_in_line.
//   node scripts/generate-link-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/link_cases.json');

const { computeLinks } = await load('editor/common/languages/linkComputer.js');

const { between, chance, pick } = corpus(20261211);

const pieces = [
    'http://example.com',
    'https://a.b/c?d=e#f',
    'HTTP://X.Y',
    'Https://Mixed.Case/Path',
    'file:///tmp/a.txt',
    'FILE://host/x',
    'ftp://nowhere',
    'http:/one-slash',
    'http//no-colon',
    'httpx://other',
    'http://[::1]:8080/path',
    'http://a.b/(c)',
    'http://a.b/[d]',
    'http://a.b/{e}',
    '(http://a.b/(c))',
    '[http://a.b/[d]]',
    '{http://a.b/{e}}',
    'http://a.b/c)',
    'http://a.b/c]',
    'http://a.b/c}',
    'http://a.b/*x*',
    'http://',
    'https://',
    'See ',
    'text',
    ' ',
    '  ',
    '\t',
    '(',
    ')',
    '[',
    ']',
    '{',
    '}',
    '"',
    "'",
    '`',
    '*',
    '.',
    ',',
    ';',
    ':',
    '<',
    '>',
    '|',
    '、',
    '。',
    '…',
    '（',
    '）',
    '’',
    'é',
    '😀',
];

const cases = [];
for (let n = 0; n < 3000; n++) {
    const text = Array.from({ length: between(1, 9) }, () => pick(pieces)).join(chance(0.5) ? '' : ' ');
    const links = computeLinks({ getLineCount: () => 1, getLineContent: () => text }).map((link) => [
        link.range.startColumn,
        link.range.endColumn,
        link.url,
    ]);
    cases.push({ line: text, links });
}

record('generate-link-cases.mjs', output, {}, cases);
