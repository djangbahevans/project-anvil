// What the scripts that record brackets and what is inside them share: lines of brackets, strings
// with escapes and right-to-left text, the tokens that a tokenizer would make of them, and a
// language that has them, in VS Code's text model.
import { load } from './vscode-editor.mjs';

const { MetadataConsts, StandardTokenType } = await load('editor/common/encodedTokenAttributes.js');
const { EncodedTokenizationResult, TokenizationRegistry } = await load('editor/common/languages.js');
const { ILanguageService } = await load('editor/common/languages/language.js');
const { ILanguageConfigurationService } = await load('editor/common/languages/languageConfigurationRegistry.js');
const { NullState } = await load('editor/common/languages/nullTokenize.js');

export const pieces = [
    'f(', 'alpha', ', ', ' ', '"he said \\"hi\\" ok"', "'x'", '`t`', '"', "'", '(', ')', '{', '}', '[', ']',
    'é', '😀', '"שלום"', '""', "'\\n'", 'beta gamma', '=>', '"a\\\\"', '"(x"', "')'", '"[a]"', '`{`',
];

// What a tokenizer would make of a line: a string from a quote to the same quote, in pieces at its
// escape sequences, and the rest in runs of spaces and of other characters, with every bracket a
// token of its own as the tokenizers of languages make them.
export function tokensOf(line) {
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
export const shown = (token) => token.kind !== 'other' || (token.begin * 7 + token.end) % 3 !== 0;

// The columns of a line where a caret can be, 1-based in UTF-16 units.
export function columns(text) {
    const result = [];
    for (let i = 0; i <= text.length; i++) {
        const code = text.charCodeAt(i);
        if (!(code >= 0xdc00 && code <= 0xdfff)) {
            result.push(i + 1);
        }
    }
    return result;
}

// Registers the language with brackets and the tokenizer; the disposables own both.
export function registerTokenizedLanguage(instantiationService, disposables) {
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
    return languageId;
}
