// Records what a double click selects in VS Code just inside a bracket or a quote, as
// tests/core/data/block_selection_cases.json: random lines of brackets, strings with escapes and
// right-to-left text, tokenized by a rule of the script, and double clicks at random places and
// beside the brackets and quotes. tests/core/block_selection_test.cpp replays the cases with the
// same tokens as highlighter spans.
//   node scripts/generate-block-selection-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/block_selection_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { NavigationCommandRevealType } = await load('editor/browser/coreCommands.js');
const { ViewController } = await load('editor/browser/view/viewController.js');
const { ViewUserInputEvents } = await load('editor/browser/view/viewUserInputEvents.js');
const { MetadataConsts, StandardTokenType } = await load('editor/common/encodedTokenAttributes.js');
const { EncodedTokenizationResult, TokenizationRegistry } = await load('editor/common/languages.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { NullState } = await load('editor/common/languages/nullTokenize.js');
const { MonospaceLineBreaksComputerFactory } = await load('editor/common/viewModel/monospaceLineBreaksComputer.js');
const { ViewModel } = await load('editor/common/viewModel/viewModelImpl.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { TestLanguageConfigurationService } = await load('editor/test/common/modes/testLanguageConfigurationService.js');
const { TestConfiguration } = await load('editor/test/browser/config/testConfiguration.js');
const { createCodeEditorServices } = await load('editor/test/browser/testCodeEditor.js');
const { TestThemeService } = await load('platform/theme/test/common/testThemeService.js');

const { between, chance, pick } = corpus(20261209);

const pieces = [
    'f(', 'alpha', ', ', ' ', '"he said \\"hi\\" ok"', "'x'", '`t`', '"', "'", '(', ')', '{', '}', '[', ']',
    'é', '😀', '"שלום"', '""', "'\\n'", 'beta gamma', '=>', '"a\\\\"',
];

// What a tokenizer would make of a line: a string from a quote to the same quote, in pieces at its
// escape sequences, and the rest in runs of spaces and of other characters, with every bracket a
// token of its own as the tokenizers of languages make them.
function tokensOf(line) {
    const tokens = [];
    let i = 0;
    while (i < line.length) {
        const c = line[i];
        if (c === '"' || c === "'" || c === '`') {
            let at = i;
            let begin = i;
            let closed = false;
            for (at = i + 1; at < line.length; at++) {
                if (line[at] === '\\' && at + 1 < line.length) {
                    if (at > begin) tokens.push({ begin, end: at, kind: 'string' });
                    tokens.push({ begin: at, end: at + 2, kind: 'escape' });
                    at++;
                    begin = at + 1;
                } else if (line[at] === c) {
                    closed = true;
                    at++;
                    break;
                }
            }
            if (!closed) at = line.length;
            if (at > begin) tokens.push({ begin, end: at, kind: 'string' });
            i = at;
        } else {
            let at = i + 1;
            const space = c === ' ';
            while (
                at < line.length &&
                !'"\'`(){}[]'.includes(line[at]) &&
                !'(){}[]'.includes(c) &&
                (line[at] === ' ') === space
            ) {
                at++;
            }
            tokens.push({ begin: i, end: at, kind: 'other' });
            i = at;
        }
    }
    return tokens;
}

// Whether a token that is not a string is given to Anvil as a span or left a gap.
const shown = (token) => token.kind !== 'other' || (token.begin * 7 + token.end) % 3 !== 0;

// The columns of a line where a caret can be, 1-based in UTF-16 units.
function columns(text) {
    const result = [];
    for (let i = 0; i <= text.length; i++) {
        const code = text.charCodeAt(i);
        if (!(code >= 0xdc00 && code <= 0xdfff)) {
            result.push(i + 1);
        }
    }
    return result;
}

function run(lines) {
    const disposables = new DisposableStore();
    let viewModel;
    try {
        const instantiationService = createCodeEditorServices(disposables);
        const languageService = instantiationService.get(ILanguageService);
        const languageConfigurationService = instantiationService.get(ILanguageConfigurationService);
        const languageId = 'blockTestMode';
        disposables.add(languageService.registerLanguage({ id: languageId }));
        disposables.add(
            languageConfigurationService.register(languageId, {
                brackets: [['{', '}'], ['[', ']'], ['(', ')']],
            }),
        );
        const encodedLanguageId = languageService.languageIdCodec.encodeLanguageId(languageId);
        // Neighboring tokens differ in color, or the model joins them into one and brackets stay unfound.
        const metadata = (type, index) =>
            ((encodedLanguageId << MetadataConsts.LANGUAGEID_OFFSET) |
                (type << MetadataConsts.TOKEN_TYPE_OFFSET) |
                MetadataConsts.BALANCED_BRACKETS_MASK |
                ((1 + (index % 2)) << MetadataConsts.FOREGROUND_OFFSET)) >>>
            0;
        disposables.add(
            TokenizationRegistry.register(languageId, {
                getInitialState: () => NullState,
                tokenize: undefined,
                tokenizeEncoded: (line, _hasEOL, state) => {
                    const tokens = tokensOf(line);
                    const result = new Uint32Array(Math.max(tokens.length, 1) * 2);
                    tokens.forEach((token, index) => {
                        result[index * 2] = token.begin;
                        result[index * 2 + 1] = metadata(token.kind === 'other' ? StandardTokenType.Other : StandardTokenType.String, index);
                    });
                    return new EncodedTokenizationResult(result, [], state);
                },
            }),
        );

        const configuration = disposables.add(new TestConfiguration({}));
        const factory = MonospaceLineBreaksComputerFactory.create(configuration.options);
        const model = disposables.add(instantiateTextModel(instantiationService, lines.join('\n'), languageId));
        model.tokenization.forceTokenization(model.getLineCount());
        viewModel = new ViewModel(
            1,
            configuration,
            model,
            factory,
            factory,
            null,
            disposables.add(new TestLanguageConfigurationService()),
            new TestThemeService(),
            { setVisibleLines() {} },
            { batchChanges: (callback) => callback() },
        );
        const none = { paste() {}, type() {}, compositionType() {}, startComposition() {}, endComposition() {}, cut() {} };
        const controller = new ViewController(configuration, viewModel, new ViewUserInputEvents(viewModel.coordinatesConverter), none);

        const clicks = [];
        for (let n = between(4, 10); n > 0; n--) {
            const line = between(1, lines.length);
            const text = lines[line - 1];
            const near = [];
            for (let k = 0; k < text.length; k++) {
                if ('"\'`(){}[]'.includes(text[k])) near.push(k + 1, k + 2);
            }
            const candidates = columns(text);
            const column = near.length > 0 && chance(0.7) ? pick(near.filter((c) => candidates.includes(c)).concat(candidates[0])) : pick(candidates);
            controller.dispatchMouse({
                position: new Position(line, column),
                mouseColumn: column,
                startedOnLineNumbers: false,
                revealType: NavigationCommandRevealType.Minimal,
                mouseDownCount: 2,
                inSelectionMode: false,
                altKey: false,
                ctrlKey: false,
                metaKey: false,
                shiftKey: false,
                leftButton: true,
                middleButton: false,
                onInjectedText: false,
            });
            const s = viewModel.getSelections()[0];
            clicks.push({ line, column, selection: [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn] });
        }
        return clicks;
    } finally {
        viewModel?.dispose();
        disposables.dispose();
    }
}

// VS Code does not match a bracket in a string, and Anvil does not tokenize to know it is in one
// (see brackets.hpp), so a bracket in a string does not occur.
const bracketInString = (line) =>
    tokensOf(line).some((token) => token.kind !== 'other' && /[(){}[\]]/.test(line.slice(token.begin, token.end)));

const cases = [];
while (cases.length < 600) {
    const lines = Array.from({ length: between(1, 3) }, () =>
        Array.from({ length: between(1, 8) }, () => pick(pieces)).join(chance(0.3) ? ' ' : ''),
    );
    if (lines.some(bracketInString)) {
        continue;
    }
    const spans = lines.map((line) =>
        tokensOf(line)
            .filter(shown)
            .map((token) => [token.begin, token.end, token.kind]),
    );
    cases.push({ lines, spans, clicks: run(lines) });
}

record('generate-block-selection-cases.mjs', output, {}, cases);
