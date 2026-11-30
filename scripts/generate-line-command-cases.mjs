// Records what VS Code's Delete Line, Insert Line Below and Above, Join Lines and Sort Lines do, as
// tests/core/data/line_command_cases.json, on a corpus of texts and selections in a language
// without a configuration and, for the indentation of inserted lines, in C++.
// tests/core/line_commands_test.cpp replays the cases against core::EditController. The sorting is
// that of the running Node.js with the locale `en-US`, so run this on one with full ICU data.
//   node scripts/generate-line-command-cases.mjs [--check]
import fs from 'node:fs';
import path from 'node:path';
import { builtinLanguageContributions } from './builtin-languages.mjs';
import { corpus, load, record, root, vscodeDir } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/line_command_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { LanguageConfigurationFileHandler } = await load(
    'workbench/contrib/codeEditor/common/languageConfigurationExtensionPoint.js',
);
const { parse } = await load('base/common/json.js');
const actions = await load('editor/contrib/linesOperations/browser/linesOperations.js');

// Sorting follows the locale of the editor, which is `en-US` here whatever the machine's is. VS
// Code makes its collator when it first sorts.
const Collator = Intl.Collator;
Intl.Collator = function (locales, options) {
    return new Collator(locales ?? 'en-US', options);
};

const commands = {
    deleteLines: actions.DeleteLinesAction,
    insertLineAfter: actions.InsertLineAfterAction,
    insertLineBefore: actions.InsertLineBeforeAction,
    joinLines: actions.JoinLinesAction,
    sortLinesAscending: actions.SortLinesAscendingAction,
    sortLinesDescending: actions.SortLinesDescendingAction,
};

let cppMerged = {};
for (const { folder, language } of builtinLanguageContributions(vscodeDir)) {
    if (language.id === 'cpp' && typeof language.configuration === 'string') {
        cppMerged = { ...cppMerged, ...parse(fs.readFileSync(path.join(folder, language.configuration), 'utf8'), []) };
    }
}
const cpp = LanguageConfigurationFileHandler.extractValidConfig('cpp', cppMerged);

const { between, chance, pick, selectionsFor } = corpus(20260416);

const indents = ['', '', '', '  ', '    ', '        ', '\t', '\t\t', ' ', '  \t'];
// Symbols outside ASCII, other than emoji, are left out: the collator puts many of them among the
// ASCII punctuation, and the editor's collation after it.
const bodies = [
    'foo()', 'bar baz', 'if (x) {', '}', 'return;', '// note', '/**', ' * text', ' */', 'x = {', 'call(a,',
    'é naïve', 'e', 'E', 'é', 'f', 'a', 'A', 'b', 'B', 'ab', 'aB', 'Ab', 'a10', 'a2', 'a1', 'a01', '10', '9',
    '007', '7', '_a', '-a', '.a', 'a b', 'a_b', 'a-b', 'a.b', 'a\tb', '~a', '$a', '(a)', '[a]', '"a"', "'a'",
    'résumé', 'resume', 'Resume', 'æ', 'ae', 'ß', 'ss', 'ø', 'o', 'Ω', 'ω', 'файл', '中文', '😀',
    'word ', 'word\t', 'two  ', '', '', '',
];
const line = () => pick(indents) + pick(bodies) + (chance(0.1) ? pick([' ', '  ', '\t']) : '');

function run(command, language, options, lines, selections) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        services.invokeFunction((accessor) => {
            if (language === 'cpp') {
                disposables.add(accessor.get(ILanguageService).registerLanguage({ id: 'cpp' }));
                disposables.add(accessor.get(ILanguageConfigurationService).register('cpp', cpp, 100));
            }
        });
        const model = disposables.add(
            instantiateTextModel(services, lines.join('\n'), language === 'cpp' ? 'cpp' : 'plaintext', {
                tabSize: options.tabSize,
                indentSize: options.tabSize,
                insertSpaces: options.insertSpaces,
            }),
        );
        const editor = disposables.add(instantiateTestCodeEditor(services, model));
        const viewModel = editor.getViewModel();
        viewModel.setHasFocus(true);
        viewModel.setSelections(
            'cases',
            selections.map(([al, ac, pl, pc]) => new Selection(al, ac, pl, pc)),
        );
        const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];
        const current = viewModel.getSelections().map(toArray);
        try {
            const action = new commands[command]();
            services.invokeFunction((accessor) => action.run(accessor, editor, {}));
        } catch (error) {
            // Join Lines asks for overlapping edits for some selections, which the model refuses.
            if (!String(error).includes('Overlapping ranges')) {
                throw error;
            }
        }
        return {
            selections: current,
            expectedLines: model.getLinesContent(),
            expectedSelections: viewModel.getSelections().map(toArray),
        };
    } finally {
        disposables.dispose();
    }
}

const names = [...Object.keys(commands), 'joinLines', 'sortLinesAscending', 'deleteLines'];
const cases = [];
for (let n = 0; n < 4000; n++) {
    const command = pick(names);
    const language = command.startsWith('insert') && chance(0.6) ? 'cpp' : 'plaintext';
    const options = { tabSize: pick([2, 4, 4]), insertSpaces: chance(0.75) };
    const lines = Array.from({ length: between(1, 6) }, line);
    const selections = selectionsFor(lines);
    if (selections.length > 1 && chance(0.4)) {
        selections.unshift(...selections.splice(between(1, selections.length - 1), 1));
    }
    cases.push({ command, language, ...options, lines, ...run(command, language, options, lines, selections) });
}

record('generate-line-command-cases.mjs', output, {}, cases);
