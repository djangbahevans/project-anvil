// Records what VS Code does with indentation, as tests/core/data/indent_cases.json: random
// sequences of Enter, typed characters, Tab, Indent Line, Outdent Line, cursor movement and undo
// run through the editor's cursor machinery with the language configurations of built-in
// languages, with the text and the selections after every step. tests/core/indent_rules_test.cpp
// replays the cases against core::EditController. The text has no tokens, so brackets in strings
// and comments count.
//   node scripts/generate-indent-cases.mjs [--check]
import fs from 'node:fs';
import path from 'node:path';
import { builtinLanguageContributions } from './builtin-languages.mjs';
import { corpus, load, record, root, vscodeDir } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/indent_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { CoreEditingCommands, CoreNavigationCommands } = await load('editor/browser/coreCommands.js');
const { TypeOperations } = await load('editor/common/cursor/cursorTypeOperations.js');
const { LanguageConfigurationFileHandler } = await load(
    'workbench/contrib/codeEditor/common/languageConfigurationExtensionPoint.js',
);
const { parse } = await load('base/common/json.js');

const { between, chance, pick } = corpus(20260414);

// The configuration of a built-in language as the editor registers it, or null for plain text.
function configurationOf(id) {
    let merged = null;
    for (const { folder, language } of builtinLanguageContributions(vscodeDir)) {
        if (language.id === id && typeof language.configuration === 'string') {
            merged = { ...merged, ...parse(fs.readFileSync(path.join(folder, language.configuration), 'utf8'), []) };
        }
    }
    return merged && LanguageConfigurationFileHandler.extractValidConfig(id, merged);
}

const braces = [
    'if (x) {', 'while (x)', 'for (;;) {', 'else', 'if (a)', '} else {', '}', '};', '})', 'foo();', 'x = {',
    'call(a, [', '],', ')', 'a', 'return;', '// note', '/**', '/** text', ' * text', ' * text', ' */', '/* one */',
    'case 1:', 'default:', 'switch (x) {', 'public:', '{', '[', '(', '"{"', 'x => {', '', '', '',
];
const bodies = {
    cpp: braces,
    javascript: braces,
    typescript: [...braces, 'interface A {', '`${x}`'],
    java: braces,
    python: ['def f():', 'if x:', 'else:', 'return', 'return x', 'pass', 'x = [', ']', 'class A:', 'for a in b:', 'raise E', '# note', 'x = 1', 'f(', ')', '', '', 'break', 'continue'],
    css: ['a {', '}', 'color: red;', '/* c */', '@media x {', '', 'b,', '/**', ' * x'],
    html: ['<div>', '</div>', '<p>text</p>', '<br>', '<ul>', '<li>', '<!--', '-->', 'text', '', '<a href="x">'],
    ruby: ['def f', 'end', 'if x', 'else', 'class A', 'do |a|', 'x = {', '}', 'puts 1', '', 'while x', 'when 1', '# note'],
    lua: ['function f()', 'end', 'if x then', 'else', 'for a in b do', 'local x = {', '}', 'return', '', '-- note'],
    json: ['{', '}', '"a": 1,', '"b": [', ']', '"c": {', '', '// note'],
    plaintext: ['text', '(', ')', 'a {', '}', '', 'x ['],
};
const indents = ['', '', '', '  ', '    ', '    ', '        ', '\t', '\t\t', ' ', '      ', '   ', '     '];
const typed = ['{', '}', '}', '}', '(', ')', ']', '[', ':', '/', '*', '*', ' ', 'a', 'e', 'n', 'd', 's', '<', '>', '"', '.', ';'];
// Words that the rules look for, which single characters at random seldom spell.
const words = [['e', 'n', 'd'], ['e', 'l', 's', 'e'], ['/', '*', '*'], ['<', '/', 'd', 'i', 'v', '>']];
const levels = ['full', 'full', 'full', 'full', 'full', 'full', 'full', 'advanced', 'brackets', 'keep', 'none'];

// The lines of a block comment, as Enter writes them, with some lines moved a few spaces: the
// alignment that Indent Line and Outdent Line keep.
const commented = new Set(['cpp', 'javascript', 'typescript', 'java']);
function commentBlock() {
    const base = pick(['', '  ', '    ', '\t', '   ']);
    const slack = () => pick(['', '', ' ', '  ']);
    const lines = [base + '/**'];
    for (let i = between(1, 3); i > 0; i--) {
        lines.push(base + slack() + ' * ' + pick(['text', '', 'a']).trimEnd());
    }
    if (chance(0.7)) {
        lines.push(base + slack() + ' */');
    }
    if (chance(0.5)) {
        lines.push(base + slack() + pick(['x', 'foo();', '']));
    }
    return lines;
}

const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];

function run(languageId, options, lines, selections, steps) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const configuration = configurationOf(languageId);
        services.invokeFunction((accessor) => {
            if (configuration) {
                disposables.add(accessor.get(ILanguageService).registerLanguage({ id: languageId }));
                disposables.add(accessor.get(ILanguageConfigurationService).register(languageId, configuration, 100));
            }
        });
        const model = disposables.add(
            instantiateTextModel(services, lines.join('\n'), configuration ? languageId : 'plaintext', {
                tabSize: options.tabSize,
                indentSize: options.tabSize,
                insertSpaces: options.insertSpaces,
                trimAutoWhitespace: options.trimAutoWhitespace,
            }),
        );
        const editor = disposables.add(
            instantiateTestCodeEditor(services, model, { autoIndent: options.autoIndent }),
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
            } else if (step === 'enter') {
                viewModel.type('\n', 'keyboard');
            } else if (step === 'tab') {
                CoreEditingCommands.Tab.runEditorCommand(null, editor, null);
            } else if (step === 'indent') {
                editor.pushUndoStop();
                editor.executeCommands('cases', TypeOperations.indent(viewModel.cursorConfig, model, editor.getSelections()));
                editor.pushUndoStop();
            } else if (step === 'outdent') {
                CoreEditingCommands.Outdent.runCoreEditingCommand(editor, viewModel, null);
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

// Mostly one caret at the end of a line, which is where Enter is pressed.
function startingSelections(lines) {
    if (lines.length > 1 && chance(0.25)) {
        const first = between(1, lines.length - 1);
        const last = between(first + 1, lines.length);
        return [[first, between(1, lines[first - 1].length + 1), last, between(1, lines[last - 1].length + 1)]];
    }
    const count = chance(0.85) ? 1 : between(2, 3);
    const chosen = new Map();
    for (let i = 0; i < count; i++) {
        const line = between(1, lines.length);
        const length = lines[line - 1].length;
        const column = chance(0.65) ? length + 1 : between(1, length + 1);
        const other = chance(0.1) ? between(1, length + 1) : column;
        chosen.set(`${line}`, [line, other, line, column]);
    }
    return [...chosen.values()];
}

const cases = [];
const languages = Object.keys(bodies);
for (let n = 0; n < 3000; n++) {
    const language = pick(languages);
    const options = {
        autoIndent: pick(levels),
        insertSpaces: chance(0.8),
        tabSize: pick([2, 4, 4]),
        trimAutoWhitespace: chance(0.85),
    };
    const lines = chance(0.2) && commented.has(language) ? commentBlock() : Array.from({ length: between(1, 5) }, () => {
        const body = pick(bodies[language]);
        return pick(indents) + body;
    });
    const selections = startingSelections(lines);
    // The editor splits typing into undo steps at spaces and wherever the cursor was moved, which
    // is not what these cases are about: a case with undo has neither.
    const undoes = chance(0.12);
    const steps = Array.from({ length: between(1, 9) }, () => {
        const roll = between(1, 100);
        if (roll <= 30) {
            return [['enter']];
        }
        if (roll <= 62) {
            const character = pick(typed);
            return [['type', undoes && character === ' ' ? 'a' : character]];
        }
        if (roll <= 68) {
            return pick(words).map((character) => ['type', character]);
        }
        if (roll <= 76) {
            return [['tab']];
        }
        if (roll <= 80) {
            return [['indent']];
        }
        if (roll <= 84) {
            return [['outdent']];
        }
        if (undoes) {
            return [['undo']];
        }
        return [[pick(['left', 'right'])]];
    }).flat();
    const states = run(language, options, lines, selections, steps);
    cases.push({
        language,
        ...options,
        lines,
        selections,
        steps: steps.map(([step, character], i) => [step, character ?? '', ...states[i]]),
    });
}

record('generate-indent-cases.mjs', output, {}, cases);
