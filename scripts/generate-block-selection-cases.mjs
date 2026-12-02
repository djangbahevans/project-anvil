// Records what a double click selects in VS Code just inside a bracket or a quote, as
// tests/core/data/block_selection_cases.json: random lines of brackets, strings with escapes and
// right-to-left text, tokenized by a rule of the script, and double clicks at random places and
// beside the brackets and quotes. tests/core/editing_test.cpp replays the cases with the
// same tokens as highlighter spans.
//   node scripts/generate-block-selection-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';
import { columns, pieces, registerTokenizedLanguage, shown, tokensOf } from './vscode-tokens.mjs';

const output = path.join(root, 'tests/core/data/block_selection_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Position } = await load('editor/common/core/position.js');
const { NavigationCommandRevealType } = await load('editor/browser/coreCommands.js');
const { ViewController } = await load('editor/browser/view/viewController.js');
const { ViewUserInputEvents } = await load('editor/browser/view/viewUserInputEvents.js');
const { MonospaceLineBreaksComputerFactory } = await load('editor/common/viewModel/monospaceLineBreaksComputer.js');
const { ViewModel } = await load('editor/common/viewModel/viewModelImpl.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { TestLanguageConfigurationService } = await load('editor/test/common/modes/testLanguageConfigurationService.js');
const { TestConfiguration } = await load('editor/test/browser/config/testConfiguration.js');
const { createCodeEditorServices } = await load('editor/test/browser/testCodeEditor.js');
const { TestThemeService } = await load('platform/theme/test/common/testThemeService.js');

const { between, chance, pick } = corpus(20261209);

function run(lines) {
    const disposables = new DisposableStore();
    let viewModel;
    try {
        const instantiationService = createCodeEditorServices(disposables);
        const languageId = registerTokenizedLanguage(instantiationService, disposables);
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

const cases = [];
while (cases.length < 600) {
    const lines = Array.from({ length: between(1, 3) }, () =>
        Array.from({ length: between(1, 8) }, () => pick(pieces)).join(chance(0.3) ? ' ' : ''),
    );
    const spans = lines.map((line) =>
        tokensOf(line)
            .filter(shown)
            .map((token) => [token.begin, token.end, token.kind]),
    );
    cases.push({ lines, spans, clicks: run(lines) });
}

record('generate-block-selection-cases.mjs', output, {}, cases);
