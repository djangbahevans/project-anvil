// Records what VS Code does while pairs are typed, as tests/core/data/auto_closing_cases.json:
// random sequences of typed characters, Backspace, cursor movement and undo run through the
// editor's cursor machinery with the language configurations of built-in languages, with the text
// and the selections after every step. tests/core/auto_closing_test.cpp replays the cases against
// core::EditController. The text has no tokens, so `notIn` is not part of the cases.
//   node scripts/generate-auto-closing-cases.mjs [--check]
import fs from 'node:fs';
import path from 'node:path';
import { builtinLanguageContributions } from './builtin-languages.mjs';
import { corpus, load, record, root, vscodeDir } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/auto_closing_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { CoreEditingCommands, CoreNavigationCommands } = await load('editor/browser/coreCommands.js');
const { parse } = await load('base/common/json.js');

const languages = ['cpp', 'javascript', 'python', 'html', 'plaintext'];

// The configuration of a built-in language in the form that the registry of the editor takes, as
// the extension point of language configurations makes it.
function configurationOf(id) {
    if (id === 'plaintext') {
        return null;
    }
    let merged = {};
    for (const { folder, language } of builtinLanguageContributions(vscodeDir)) {
        if (language.id === id && typeof language.configuration === 'string') {
            merged = { ...merged, ...parse(fs.readFileSync(path.join(folder, language.configuration), 'utf8'), []) };
        }
    }
    const pair = (p) => (Array.isArray(p) ? { open: p[0], close: p[1] } : p);
    return {
        comments: merged.comments,
        brackets: merged.brackets,
        autoClosingPairs: merged.autoClosingPairs?.map(pair),
        surroundingPairs: merged.surroundingPairs?.map(pair),
        autoCloseBefore: merged.autoCloseBefore,
    };
}

const { between, chance, pick, selectionsFor } = corpus(20260410);

const bodies = ['', '', '', 'a', 'foo', '()', '"x"', ') ]', 'a)', '(a', 'x(', '/*', '*/', '[1, 2]', 'x = ', "don't", '\\', 'é ', 'f', '<!-', '}', '{ }', "''", '`'];
const typed = ['(', '(', '(', ')', ')', '[', ']', '{', '{', '}', '"', '"', "'", "'", '`', '/', '*', '*', '<', '>', '!', '-', 'a', 'f', 'é', '\\', ';', '.', ' '];
const strategies = ['languageDefined', 'languageDefined', 'languageDefined', 'languageDefined', 'always', 'beforeWhitespace', 'never'];
// Openings of several characters, which single characters at random seldom spell.
const bursts = [['/', '*'], ['/', '*', '*'], ['<', '!', '-', '-'], ['f', '"'], ['(', '*']];
const surrounds = ['languageDefined', 'languageDefined', 'languageDefined', 'quotes', 'brackets', 'never'];

const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];

function run(languageId, options, lines, selections, steps) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const configuration = configurationOf(languageId);
        services.invokeFunction((accessor) => {
            if (languageId !== 'plaintext') {
                disposables.add(accessor.get(ILanguageService).registerLanguage({ id: languageId }));
                disposables.add(accessor.get(ILanguageConfigurationService).register(languageId, configuration));
            }
        });
        const model = disposables.add(instantiateTextModel(services, lines.join('\n'), languageId));
        const editor = disposables.add(
            instantiateTestCodeEditor(services, model, { ...options, autoIndent: 'none', useTabStops: false }),
        );
        const viewModel = editor.getViewModel();
        viewModel.setHasFocus(true);
        viewModel.setSelections(
            'cases',
            selections.map(([al, ac, pl, pc]) => new Selection(al, ac, pl, pc)),
        );
        return steps.map(([step, character]) => {
            if (step === 'type') {
                viewModel.type(character, 'keyboard');
            } else if (step === 'back') {
                CoreEditingCommands.DeleteLeft.runEditorCommand(null, editor, null);
            } else if (step === 'left') {
                CoreNavigationCommands.CursorLeft.runCoreEditorCommand(viewModel, {});
            } else if (step === 'right') {
                CoreNavigationCommands.CursorRight.runCoreEditorCommand(viewModel, {});
            } else {
                model.undo();
            }
            return [model.getValue(), viewModel.getSelections().map(toArray)];
        });
    } finally {
        disposables.dispose();
    }
}

// Mostly carets, which complete pairs; now and then selections, which are surrounded.
function startingSelections(lines) {
    if (chance(0.3)) {
        return selectionsFor(lines);
    }
    const count = chance(0.7) ? 1 : between(2, 3);
    const chosen = new Map();
    for (let i = 0; i < count; i++) {
        const line = between(1, lines.length);
        // At the end of a line is where most typing happens.
        const column = chance(0.6) ? lines[line - 1].length + 1 : between(1, lines[line - 1].length + 1);
        chosen.set(`${line}:${column}`, [line, column, line, column]);
    }
    return [...chosen.values()];
}

const cases = [];
for (let n = 0; n < 1500; n++) {
    const language = pick(languages);
    const options = {
        autoClosingBrackets: pick(strategies),
        autoClosingQuotes: pick(strategies),
        autoClosingComments: pick(strategies),
        autoSurround: pick(surrounds),
    };
    const lines = Array.from({ length: between(1, 3) }, () => pick(bodies));
    const selections = startingSelections(lines);
    // The editor splits typing into undo steps at spaces and wherever the cursor was moved, which
    // is not what these cases are about: a case with undo has neither.
    const undoes = chance(0.2);
    const steps = Array.from({ length: between(1, 14) }, () => {
        if (!undoes && chance(0.1)) {
            return pick(bursts).map((character) => ['type', character]);
        }
        const roll = between(1, 100);
        if (roll <= 70) {
            const character = pick(typed);
            return ['type', undoes && character === ' ' ? 'a' : character];
        }
        if (roll <= 82) {
            return ['back'];
        }
        if (undoes) {
            return roll <= 92 ? ['undo'] : ['type', pick(['(', '{', '"'])];
        }
        return [roll <= 91 ? 'left' : 'right'];
    }).flatMap((step) => (Array.isArray(step[0]) ? step : [step]));
    const states = run(language, options, lines, selections, steps);
    cases.push({
        language,
        ...options,
        lines,
        selections,
        steps: steps.map(([step, character], i) => [step, character ?? '', ...states[i]]),
    });
}

record('generate-auto-closing-cases.mjs', output, {}, cases);
