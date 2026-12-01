// Records how VS Code scores the selector of a language feature provider against a document, and
// in which order its registry gives the providers of a document, as
// tests/core/data/language_selector_cases.json and
// tests/core/data/language_feature_registry_cases.json. The selectors are the arrays of document
// filters that the extension host sends with a registration (`IDocumentFilterDto`), over documents
// of several schemes, languages and paths. tests/core/language_selector_test.cpp and
// tests/workbench/provider_registry_test.cpp replay the cases.
//   node scripts/generate-language-selector-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const selectorOutput = path.join(root, 'tests/core/data/language_selector_cases.json');
const registryOutput = path.join(root, 'tests/core/data/language_feature_registry_cases.json');

const { score } = await load('editor/common/languageSelector.js');
const { LanguageFeatureRegistry } = await load('editor/common/languageFeatureRegistry.js');
const { URI } = await load('base/common/uri.js');

const { between, chance, pick } = corpus(505);

const languages = ['typescript', 'javascript', 'python', 'plaintext', '*'];
const schemes = ['file', 'untitled', 'vscode-userdata', 'http', '*'];
const patterns = [
    '**/*.ts', '*.ts', '**/*.{ts,tsx}', '{**/*.ts,**/*.js}', '**/package.json', '**/src/**', 'src/**',
    '/src/**', '/a/b/*.ts', '/a/**', '/a/**/b.ts', '/**/*.ts', '**', '**/**', 'a/b.ts', '/a/b.ts',
    '*', '/*', '/a/*', '/a/?.ts', '**/?.ts', '**/[ab].ts', '**/[!a].ts', '**/[a-c]*', '/a/{b,c}/*.ts',
    '{a,b}', '**/test/**/*.ts', '**/*.d.ts', '**/.git/**', '**/node_modules', '/a/b/', ' **/*.ts ',
    '**/*.[tj]s', '**/{a,b}.ts', '/a/b/c/**', '**/c', '**/b/c.ts', '/a/*/c.ts', '/a/**/*', '**/a/**',
    '{,/a}/b', '*/b.ts', 'Untitled-*', '**/Untitled-1', '/a/b c.ts', '**/*.ts?', '/a/b.ts{,x}',
    '/a/{b', '/a/[bc', '/a/b[!c]*', '**/*.t[sx]*', '/a/**/**/b.ts', '/a/b/**', '/**',
];
const bases = ['/a', '/a/', '/a/b', '/ab', '/', '/a/./b', '/a/../a', '//a//b', '/x', '/a/b/c'];
const relatives = ['*.ts', '**/*.ts', 'b.ts', '**/c.ts', '{b,c}/*.ts', '*', '**', 'b/*.ts', 'c.ts', '/c.ts'];
const paths = [
    '/a/b.ts', '/a/b/c.ts', '/a/b/c.d.ts', '/b.ts', '/a/c.js', '/a/b/c/d/e.ts', '/src/a.ts', '/a/src/x/y.ts',
    '/a/test/x/y.ts', '/a/.git/config', '/a/node_modules', '/a/b/', '/a', '/', '/a/b c.ts', '/a/b/c',
    '/package.json', '/a/package.json', '/a/ab.ts', '/a/b.tsx', '/a/é.ts', '/a/b.ts/c', '/a/c/b.ts',
    '/a/b/c/x.ts', '/ab/b.ts',
];
const untitled = ['Untitled-1', 'Untitled-2.ts', 'a/b.ts'];

const filter = () => {
    const result = {};
    if (chance(0.55)) result.language = pick(languages);
    if (chance(0.3)) result.scheme = pick(schemes);
    if (chance(0.5)) {
        result.pattern = chance(0.2) ? { base: pick(bases), pattern: pick(relatives) } : pick(patterns);
    }
    if (chance(0.1)) result.exclusive = true;
    if (chance(0.1)) result.isBuiltin = true;
    if (chance(0.04)) result.notebookType = pick(['jupyter-notebook', '*']);
    return result;
};
const selector = () => Array.from({ length: between(1, 3) }, filter);

const candidate = () => {
    const scheme = pick(['file', 'file', 'file', 'untitled', 'vscode-userdata', 'http']);
    const language = pick(languages.slice(0, 4));
    const synchronized = chance(0.9);
    if (scheme === 'file') {
        const authority = chance(0.05) ? 'server' : '';
        return { scheme, authority, path: pick(paths), language, synchronized };
    }
    return { scheme, authority: '', path: scheme === 'untitled' ? pick(untitled) : pick(paths), language, synchronized };
};
const uriOf = ({ scheme, authority, path: p }) => URI.from({ scheme, authority, path: p });

const selectorCases = [];
for (let index = 0; index < 4000; index++) {
    const sel = selector();
    const doc = candidate();
    const value = score(sel, uriOf(doc), doc.language, doc.synchronized, undefined, undefined);
    selectorCases.push({ selector: sel, ...doc, score: value });
}
record('generate-language-selector-cases.mjs', selectorOutput, {}, selectorCases);

const modelOf = (doc) => ({
    uri: uriOf(doc),
    getLanguageId: () => doc.language,
    isTooLargeForSyncing: () => !doc.synchronized,
    isForSimpleWidget: false,
});

const registryCases = [];
for (let index = 0; index < 500; index++) {
    const registry = new LanguageFeatureRegistry();
    const live = new Map();
    const steps = [];
    let next = 1;
    const count = between(6, 14);
    for (let step = 0; step < count; step++) {
        if (live.size === 0 || chance(0.45)) {
            const id = next++;
            const sel = selector();
            live.set(id, registry.register(sel, id));
            steps.push({ register: { id, selector: sel } });
        } else if (chance(0.25)) {
            const id = pick([...live.keys()]);
            live.get(id).dispose();
            live.delete(id);
            steps.push({ unregister: id });
        } else {
            const doc = candidate();
            const model = modelOf(doc);
            steps.push({ query: doc, ordered: registry.ordered(model), groups: registry.orderedGroups(model) });
        }
    }
    registryCases.push({ steps });
}
record('generate-language-selector-cases.mjs', registryOutput, {}, registryCases);
