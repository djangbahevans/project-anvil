// Records the indent guides that VS Code gives lines, and the one it makes active for a caret, as
// tests/core/data/indent_guide_cases.json, on a corpus of indented texts in a language whose blocks
// end with a closing line and in one whose blocks are off-side. Plain text is the latter, so each
// kind has a language of its own here. tests/core/indent_guides_test.cpp
// replays the cases against core::indent_guide_levels and core::active_indent_guide.
//   node scripts/generate-indent-guide-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/indent_guide_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { createModelServices, instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { ILanguageService } = await load('editor/common/languages/language.js');

const { between, chance, pick } = corpus(20261130);

const levels = [0, 1, 1, 2, 2, 3, 4];
// A text of nested blocks, with blank lines and indentation that is no whole number of levels.
function document(tabSize) {
    const lines = [];
    let level = 0;
    for (let count = between(1, 24); count > 0; count--) {
        if (chance(0.2)) {
            lines.push(pick(['', '', '  ', '\t', ' '.repeat(tabSize * 2)]));
            continue;
        }
        level = chance(0.6) ? Math.max(0, level + pick([-1, 0, 0, 1])) : pick(levels);
        let indent = chance(0.25) ? '\t'.repeat(level) : ' '.repeat(level * tabSize);
        if (chance(0.12)) {
            indent += pick([' ', '  ', ' \t', '\t']);
        }
        lines.push(indent + pick(['x', 'if a:', '{', '}', 'é', 'foo()']));
    }
    return lines;
}

function run(language, tabSize, lines, queries) {
    const disposables = new DisposableStore();
    try {
        const services = createModelServices(disposables);
        services.invokeFunction((accessor) => {
            disposables.add(accessor.get(ILanguageService).registerLanguage({ id: language }));
            disposables.add(
                accessor
                    .get(ILanguageConfigurationService)
                    .register(language, { folding: { offSide: language === 'offside' } }, 100),
            );
        });
        const model = disposables.add(
            instantiateTextModel(services, lines.join('\n'), language, {
                tabSize,
                indentSize: tabSize,
                insertSpaces: true,
            }),
        );
        const guides = model.guides.getLinesIndentGuides(1, lines.length);
        const active = queries.map(([line, first, last]) => {
            const info = model.guides.getActiveIndentGuide(line + 1, first + 1, last + 1);
            return [info.startLineNumber - 1, info.endLineNumber - 1, info.indent];
        });
        return { guides, active };
    } finally {
        disposables.dispose();
    }
}

const cases = [];
for (let i = 0; i < 1500; i++) {
    const tabSize = pick([2, 4, 4, 8]);
    const lines = document(tabSize);
    const offSide = chance(0.4);
    // The caret and the lines on screen, from zero: the caret is often outside them.
    const queries = [];
    for (let q = 0; q < 6; q++) {
        const line = between(0, lines.length - 1);
        const first = chance(0.5) ? 0 : between(0, lines.length - 1);
        const last = chance(0.5) ? lines.length - 1 : between(first, lines.length - 1);
        queries.push([line, first, last]);
    }
    const { guides, active } = run(offSide ? 'offside' : 'closing', tabSize, lines, queries);
    cases.push({ tabSize, offSide, lines, guides, queries, active });
}

record('generate-indent-guide-cases.mjs', output, {}, cases);
