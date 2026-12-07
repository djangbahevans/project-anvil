// Records what VS Code's snippet parser writes for snippets, as tests/core/data/snippet_cases.json:
// the text and every place of every tab stop with its range, its choices and its transform, for
// hand-picked snippets and for random ones put together from pieces of the syntax. Nothing resolves
// the variables, and their transforms, which are not applied, are taken off first.
// tests/core/snippet_test.cpp replays the cases against core::expand_snippet.
//   node scripts/generate-snippet-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/snippet_cases.json');

// The parser makes its regular expressions with the global constructor, and a RegExp does not give
// back the pattern as it was written.
globalThis.RegExp = class extends RegExp {
    constructor(pattern, flags) {
        super(pattern, flags);
        this.writtenPattern = String(pattern);
        this.writtenFlags = flags ?? '';
    }
};

const { SnippetParser, Placeholder, Variable, Choice, FormatString } = await load('editor/contrib/snippet/browser/snippetParser.js');

function transformOf(transform) {
    return {
        pattern: transform.regexp.writtenPattern,
        options: transform.regexp.writtenFlags,
        format: transform.children.map((part) => part instanceof FormatString
            ? [part.index, part.shorthandName ?? '', part.ifValue ?? null, part.elseValue ?? null]
            : part.toString()),
    };
}

function written(snippet) {
    const parsed = new SnippetParser().parse(snippet, true);
    parsed.walk((marker) => {
        if (marker instanceof Variable) {
            marker.transform = undefined;
        }
        return true;
    });
    parsed.resolveVariables({ resolve: () => undefined });
    const text = parsed.toString();
    const bytes = (offset) => Buffer.byteLength(text.slice(0, offset));
    const places = parsed.placeholders;
    return {
        snippet,
        text,
        placeholders: places.map((place) => {
            const offset = parsed.offset(place);
            const enclosing = parsed.enclosingPlaceholders(place)[0];
            return [
                place.index,
                bytes(offset),
                bytes(offset + parsed.fullLen(place)),
                enclosing ? places.indexOf(enclosing) : -1,
                place.choice instanceof Choice ? place.choice.options.map((option) => option.value) : [],
                place.transform ? transformOf(place.transform) : null,
            ];
        }),
    };
}

const handPicked = [
    '', 'console.log($1)', 'a$0b', 'for (${1:item} of ${2:items}) {\n\t$0\n}', '$1 = ${1:name};',
    '${1:first} ${1:second} $1', '${1:a ${2:b} c} $2', '${1:$2} ${2:x} $1', '${1:$2} ${2:$1}',
    '${1:a${1:b}}', '${1:${foo:$2}} ${2:x} $1', '${1|one,two,three|} $1', '${1|a\\,b,c\\|d,e\\\\f,g\\n|}',
    '${0|a,b|}', '${1|a,|}', '${1||}', '${1|a|', '${1|a,b}', '${0:end} $0', '$TM_FILENAME ${name:Anon} $unknown',
    '${var:${1:inner}}', '$ and $- and ${} and {}', 'price: 5$', '\\$1 \\} \\\\ \\n \\', '${1:a\\}b}',
    '${1:abc', '${1:a ${2:b', '${name:abc', '${1', '${name', '${ 1}', '$1abc ${1abc}', '$99999 ${007}',
    '${1/(.*)/${1:/upcase}/}', '${1/a\\/b/x\\/y\\\\z\\n/g}', '${1/(a)/$1 ${1} ${1:+if} ${1:-else} ${1:?yes:no} ${1:other}/i}',
    '${1/a/${1:+}/}', '${1/a/${1:?:no}/}', '${1/a/${1:+a\\}b}/}', '${1/a/${1:+a\\nb}/}', '${1/a/${x}/}',
    '${1/(/b/}', '${1/a/b/gg}', '${1/a/b/x}', '${1/a/b}', '${TM_FILENAME/(.*)\\..+$/$1/}', '${name/[/x/}',
    '${1:x} ${1/x/y/gimsu} ${1:y}', '${1:${2/a/b/gm}} $1', 'é ${1:日本} 😀 $1 $0', '\r\n\t${1:a\r\nb}',
];

const pieces = [
    '$', '{', '}', ':', ',', '|', '/', '\\', '+', '-', '?', '1', '2', '0', 'a', 'b', ' ', 'é', '\n',
    '$1', '$2', '${1', '${2:', '${1|', '|}', '${name', '${x:', '$0', '${1/', '(.)', '${1:+', 'g', '😀',
];

const { between, chance, pick } = corpus(20261207);
const generated = [];
for (let n = 0; n < 2000; n++) {
    let snippet = '';
    for (let i = between(1, 14); i > 0; i--) {
        snippet += pick(pieces);
    }
    generated.push(snippet);
}

// Snippets that are mostly well formed, which the random pieces seldom are.
function construct(depth) {
    const number = between(0, 3);
    const body = () => (depth < 3 ? sequence(depth + 1) : 'z');
    return pick([
        () => `$${number}`,
        () => `\${${number}}`,
        () => `\${${number}:${body()}}`,
        () => `\${${number}|${pick(['a', 'b c', 'x\\,y'])},${pick(['d', 'é'])}|}`,
        () => `\${${number}/(.)/\${1:${pick(['/upcase', '+y', '-n', '?y:n'])}}/${pick(['', 'g', 'i'])}}`,
        () => `$${pick(['foo', 'TM_FILENAME'])}`,
        () => `\${${pick(['foo', 'TM_FILENAME'])}:${body()}}`,
    ])();
}
function sequence(depth) {
    let text = '';
    for (let i = between(0, 3); i > 0; i--) {
        text += chance(0.5) ? construct(depth) : pick(['a', ' ', '(', ')', '\n', '=', '\\$', 'é']);
    }
    return text;
}
for (let n = 0; n < 1500; n++) {
    generated.push(sequence(0) + construct(0) + sequence(0) + (chance(0.5) ? construct(0) : ''));
}

record('generate-snippet-cases.mjs', output, {}, [...handPicked, ...generated].map(written));
