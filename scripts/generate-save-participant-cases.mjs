// Records what VS Code's save participants for `files.trimTrailingWhitespace`,
// `files.insertFinalNewline` and `files.trimFinalNewlines` do to a document, as
// tests/core/data/save_participant_cases.json, on a corpus of texts, selections, settings and
// reasons for the save. tests/core/save_participants_test.cpp replays the cases against
// core::prepare_for_save.
//   node scripts/generate-save-participant-cases.mjs [--check]
import path from 'node:path';
import { corpus, load, record, root } from './vscode-editor.mjs';

const output = path.join(root, 'tests/core/data/save_participant_cases.json');

const { DisposableStore } = await load('base/common/lifecycle.js');
const { Selection } = await load('editor/common/core/selection.js');
const { createCodeEditorServices, instantiateTestCodeEditor } = await load('editor/test/browser/testCodeEditor.js');
const { instantiateTextModel } = await load('editor/test/common/testTextModel.js');
const { TrimWhitespaceParticipant, FinalNewLineParticipant, TrimFinalNewLinesParticipant } = await load(
    'workbench/contrib/codeEditor/browser/saveParticipants.js',
);

// SaveReason of `workbench/common/editor.ts`.
const explicit = 1;
const auto = 2;

const { between, chance, pick, selectionsFor } = corpus(20261201);

const bodies = ['', '', '', 'a', 'foo()', '  indented', '\ttabbed', 'é😀', 'a b'];
const trailing = ['', '', '', ' ', '   ', '\t', ' \t ', ' ', ' 　'];
const line = () => pick(bodies) + pick(trailing);

// The lines of a text, which often ends in a run of blank ones.
function document() {
    const lines = Array.from({ length: between(1, 6) }, line);
    if (chance(0.5)) {
        lines.push(...Array.from({ length: between(1, 4) }, () => pick(['', '', '', ' ', '\t'])));
    }
    return lines;
}

async function run(settings, reason, lines, selections) {
    const disposables = new DisposableStore();
    try {
        const services = createCodeEditorServices(disposables);
        const model = disposables.add(instantiateTextModel(services, lines.join('\n'), 'plaintext', {}));
        // Without selections, no editor shows the document.
        const editors = [];
        if (selections) {
            const editor = disposables.add(instantiateTestCodeEditor(services, model));
            editor.getViewModel().setHasFocus(true);
            editor
                .getViewModel()
                .setSelections('cases', selections.map(([al, ac, pl, pc]) => new Selection(al, ac, pl, pc)));
            model.onBeforeAttached();
            editors.push(editor);
        }
        const toArray = (s) => [s.selectionStartLineNumber, s.selectionStartColumn, s.positionLineNumber, s.positionColumn];
        const current = editors[0]?.getSelections().map(toArray);
        const configuration = { getValue: (key) => settings[key] ?? (key === 'files.trimTrailingWhitespaceInRegexAndStrings') };
        const codeEditors = { listCodeEditors: () => editors };
        const editorService = { visibleEditorPanes: [] };
        const participants = [
            new TrimWhitespaceParticipant(configuration, codeEditors, editorService, undefined),
            new FinalNewLineParticipant(configuration, codeEditors),
            new TrimFinalNewLinesParticipant(configuration, codeEditors, editorService, undefined),
        ];
        const textFileModel = { textEditorModel: model, resource: model.uri };
        for (const participant of participants) {
            await participant.participate(textFileModel, { reason });
        }
        return {
            selections: current,
            expectedLines: model.getLinesContent(),
            expectedSelections: editors[0]?.getSelections().map(toArray),
        };
    } finally {
        disposables.dispose();
    }
}

const cases = [];
for (let n = 0; n < 4000; n++) {
    const trim = chance(0.6);
    const insert = chance(0.5);
    const trimFinal = chance(0.5);
    const settings = {
        'files.trimTrailingWhitespace': trim,
        'files.insertFinalNewline': insert,
        'files.trimFinalNewlines': trimFinal,
    };
    const afterDelay = chance(0.5);
    const lines = document();
    const selections = chance(0.9) ? selectionsFor(lines) : undefined;
    // The primary selection, which comes first, is not always the first in the text.
    if (selections && selections.length > 1 && chance(0.4)) {
        selections.unshift(...selections.splice(between(1, selections.length - 1), 1));
    }
    cases.push({
        trimTrailingWhitespace: trim,
        insertFinalNewline: insert,
        trimFinalNewlines: trimFinal,
        afterDelay,
        lines,
        ...(await run(settings, afterDelay ? auto : explicit, lines, selections)),
    });
}

record('generate-save-participant-cases.mjs', output, {}, cases);
