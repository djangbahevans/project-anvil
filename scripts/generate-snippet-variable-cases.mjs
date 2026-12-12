// Records the pinned VS Code snippet variable resolvers with fixed application inputs.
//   node scripts/generate-snippet-variable-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const { SnippetParser, Variable } = await load('editor/contrib/snippet/browser/snippetParser.js');
const resolvers = await load('editor/contrib/snippet/browser/snippetVariables.js');
const { Selection } = await load('editor/common/core/selection.js');
const { URI } = await load('base/common/uri.js');
const { createTextModel } = await load('editor/test/common/testTextModel.js');

const NativeDate = Date;
globalThis.Date = class extends NativeDate {
    constructor(...args) {
        super(...(args.length ? args : ['2024-02-29T23:07:05.042Z']));
    }
};
process.env.TZ = 'UTC';

const names = [...Object.keys(resolvers.KnownSnippetVariableNames), 'UNKNOWN'];
const inputs = [
    { text: '  hello world\n    second line\nlast', selection: [1, 3, 2, 11] },
    { text: '  hello world\n    second line\nlast', selection: [2, 11, 1, 3] },
    { text: 'hello world', selection: [1, 6, 1, 6] },
    { text: '', selection: [1, 1, 1, 1] },
    { text: 'é 日本 😀 word', selection: [1, 3, 1, 5] },
];
const { pick, between } = corpus(575);
for (let i = 0; i < 80; i++) {
    const text = pick([
        'one two', '  hello', 'é 日本 word', 'foo.bar', '3.14 foo', 'a-b_c',
        'one\u00a0two', '-.25foo', '',
    ]);
    const column = between(1, text.length + 1);
    inputs.push({ text, selection: [1, column, 1, column] });
}

const snippets = [
    names.map(name => `\${${name}:fallback}`).join('|'),
    '${TM_SELECTED_TEXT:${1:fallback}}-$0',
    '    $TM_SELECTED_TEXT',
    '${1:$TM_FILENAME} $1',
    '${TM_DIRECTORY:${1:default}}',
    '${UNKNOWN:$CURRENT_YEAR}',
    '$TM_CURRENT_WORD',
];
const cases = [];
for (const [index, input] of inputs.entries()) {
    const file = pick(['/work/src/example.test.cpp', '/work/.gitignore', '/file', 'Untitled-1']);
    const clipboard = pick([
        'one\r\n \n two\r\n', 'one\n\u00a0\n two\nthree', '', 'all', 'first\nsecond\nthird',
    ]);
    const cursor = index % 3;
    const spread = index % 2 === 0;
    const uri = file.startsWith('/') ? URI.file(file) : URI.from({ scheme: 'untitled', path: file });
    const model = createTextModel(input.text, 'plaintext', undefined, uri);
    const labels = {
        getUriLabel: (uri, options) => options?.relative && uri.path.startsWith('/work/')
            ? uri.path.slice(6)
            : uri.path,
    };
    const workspace = index % 3 ? '/work' : undefined;
    const comments = index % 2 ? {
        lineCommentToken: '//', blockCommentStartToken: '/*', blockCommentEndToken: '*/',
    } : {};
    const selection = new Selection(...input.selection);
    const time = new resolvers.TimeBasedVariableResolver();
    const environment = Object.fromEntries(
        names.filter(name => name.startsWith('CURRENT_'))
            .map(name => [name, time.resolve(new Variable(name))]),
    );
    const resolver = new resolvers.CompositeSnippetVariableResolver([
        new resolvers.SelectionBasedVariableResolver(model, selection, cursor, undefined),
        new resolvers.ModelBasedVariableResolver(labels, model),
        new resolvers.ClipboardBasedVariableResolver(() => clipboard, cursor, 3, spread),
        new resolvers.CommentBasedVariableResolver(model, selection, {
            getLanguageConfiguration: () => ({ comments }),
        }),
        time,
        new resolvers.WorkspaceBasedVariableResolver(workspace ? {
            getWorkspace: () => ({ id: 'test', folders: [{ uri: URI.file(workspace) }] }),
        } : undefined),
        {
            resolve: ({ name }) => ({
                RANDOM: '123456', RANDOM_HEX: 'abcdef', UUID: '01234567-89ab-4cde-8fab-0123456789ab',
            })[name],
        },
    ]);
    for (const snippet of snippets) {
        const parsed = new SnippetParser().parse(snippet, true);
        parsed.resolveVariables(resolver);
        const text = parsed.toString();
        cases.push({
            ...input, file, clipboard, cursor, spread, workspace: workspace ?? null,
            comments, environment, snippet, result: text,
            places: parsed.placeholders.map(place => [
                place.index,
                Buffer.byteLength(text.slice(0, parsed.offset(place))),
                Buffer.byteLength(text.slice(0, parsed.offset(place) + parsed.fullLen(place))),
            ]),
        });
    }
    model.dispose();
}
record('generate-snippet-variable-cases.mjs',
    path.join(root, 'tests/core/data/snippet_variable_cases.json'), {}, cases);
