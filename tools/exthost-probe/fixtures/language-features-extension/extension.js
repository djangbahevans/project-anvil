const vscode = require('vscode');

// Registers one provider of each kind that the editor keeps, and disposes them by name.
exports.activate = (context) => {
    const providers = new Map();
    context.subscriptions.push(
        vscode.commands.registerCommand('anvil.languages.register', () => {
            providers.set(
                'hover',
                vscode.languages.registerHoverProvider(
                    ['typescript', { scheme: 'file', pattern: '**/*.ts' }],
                    { provideHover: () => undefined },
                ),
            );
            providers.set(
                'definition',
                vscode.languages.registerDefinitionProvider(
                    'python',
                    { provideDefinition: () => undefined },
                ),
            );
            providers.set(
                'symbols',
                vscode.languages.registerDocumentSymbolProvider(
                    { pattern: new vscode.RelativePattern('/work', '*.py') },
                    { provideDocumentSymbols: () => [] },
                    { label: 'Fixture Symbols' },
                ),
            );
            providers.set(
                'completion',
                vscode.languages.registerCompletionItemProvider(
                    '*',
                    { provideCompletionItems: () => [], resolveCompletionItem: (item) => item },
                    '.',
                    ':',
                ),
            );
            providers.set(
                'plain-completion',
                vscode.languages.registerCompletionItemProvider('python', { provideCompletionItems: () => [] }),
            );
            // A kind of provider that the editor does not keep.
            providers.set('code-lens', vscode.languages.registerCodeLensProvider('*', { provideCodeLenses: () => [] }));
        }),
        vscode.commands.registerCommand('anvil.languages.dispose', (name) => {
            providers.get(name).dispose();
            providers.delete(name);
        }),
    );
};
