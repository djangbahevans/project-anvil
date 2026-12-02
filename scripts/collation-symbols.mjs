// The whitespace, punctuation and symbols that Node.js's `Intl.Collator('en-US')` sorts before the
// digits, in the order of the collator, and the characters it ignores, in ASCII, Latin-1,
// U+2000 to U+2BFF and the emoji blocks. generate-collation-table.mjs writes them for the editor,
// and the generator of file name cases takes its corpus from them.

// The levels of the collation: `base` tells the characters of one primary weight apart from the
// rest, `accent` adds the secondary weights and `full` the tertiary ones.
export const full = new Intl.Collator('en-US', { numeric: true });
export const accent = new Intl.Collator('en-US', { numeric: true, sensitivity: 'accent' });
export const base = new Intl.Collator('en-US', { numeric: true, sensitivity: 'base' });
// Without numbers, which make a sequence of digits one weight.
const plainBase = new Intl.Collator('en-US', { sensitivity: 'base' });
const plain = new Intl.Collator('en-US');

const ranges = [[0x20, 0x7e], [0xa0, 0xff], [0x2000, 0x2bff], [0x1f000, 0x1faff]];
export const symbols = [];
export const ignorable = [];
// Characters that the collator treats as a sequence of others (`″` as two `′`, `⑾` as `(11)`), with
// the sequence, their compatibility decomposition, when its weights are the same at the first level.
// The third weights of the characters that have the same sequence, up to case, are numbered from
// zero in the order of the collator: the sequence in lower case, its variants in lower case, the
// sequence in upper case, and so on. The number is the third weight of a letter in a name.
export const expansions = [];
for (const [first, last] of ranges) {
    for (let code = first; code <= last; code++) {
        const text = String.fromCodePoint(code);
        if (/[\p{Cc}\p{Cn}\p{Cs}]/u.test(text)) {
            continue;
        }
        const decomposed = text.normalize('NFKD');
        if (decomposed !== text && plainBase.compare(text, decomposed) === 0 && !/\p{M}/u.test(decomposed)) {
            expansions.push([code, [...decomposed].map((c) => c.codePointAt(0)), text, decomposed]);
        } else if (base.compare(`a${text}a`, 'aa') === 0) {
            // The collator ignores it or only gives it a weight at the second level.
            ignorable.push(code);
        } else if (full.compare(text, '0') < 0) {
            symbols.push(code);
        }
    }
}

const thirdWeights = (sequence, members) => {
    const forms = [sequence.toLowerCase(), sequence.toUpperCase(), ...members];
    forms.sort((a, b) => plain.compare(a, b));
    const classes = [];
    for (const form of forms) {
        if (classes.length === 0 || plain.compare(classes[classes.length - 1], form) !== 0) {
            classes.push(form);
        }
    }
    return (form) => classes.findIndex((other) => plain.compare(other, form) === 0);
};
for (const group of Map.groupBy(expansions, ([, , , decomposed]) => decomposed.toLowerCase()).values()) {
    const weight = thirdWeights(group[0][3], group.map(([, , text]) => text));
    for (const entry of group) {
        entry.push(weight(entry[2]));
    }
}
// The third weight of each capital letter of ASCII, where that of its lower case is zero.
export const upperLetters = Array.from({ length: 26 }, (_, i) => {
    const lower = String.fromCharCode(97 + i);
    const members = expansions.filter(([, , , decomposed]) => decomposed.toLowerCase() === lower).map(([, , text]) => text);
    return thirdWeights(lower, members)(lower.toUpperCase());
});

const at = (code) => String.fromCodePoint(code);
symbols.sort((a, b) => full.compare(at(a), at(b)) || a - b);
