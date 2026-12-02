const vscode = require('vscode');

// A document symbol provider for every document, which answers by the first word of the document.
// A provider that waits tells the test through the commands anvil.test.waiting and
// anvil.test.cancelled.
exports.activate = (context) => {
    const at = (line, from, to) => new vscode.Range(line, from, line, to);
    const lines = (from, to) => new vscode.Range(from, 0, to, 1);
    context.subscriptions.push(
        vscode.languages.registerDocumentSymbolProvider(
            { pattern: '**' },
            {
                provideDocumentSymbols: (document, token) => {
                    switch (document.getText().split(/\s/)[0]) {
                        case 'tree': {
                            const method = new vscode.DocumentSymbol('method', '(a)', vscode.SymbolKind.Method, lines(1, 3), at(1, 2, 8));
                            method.tags = [vscode.SymbolTag.Deprecated];
                            const outer = new vscode.DocumentSymbol('Outer', 'class', vscode.SymbolKind.Class, lines(0, 9), at(0, 6, 11));
                            outer.children = [method];
                            return [outer];
                        }
                        case 'flat':
                            return [
                                new vscode.SymbolInformation('Thing', vscode.SymbolKind.Function, 'Box', new vscode.Location(document.uri, lines(2, 4))),
                                new vscode.SymbolInformation('inner', vscode.SymbolKind.Variable, 'Thing', new vscode.Location(document.uri, lines(3, 3))),
                            ];
                        case 'empty':
                            return [];
                        case 'wait':
                            return new Promise((resolve) => {
                                vscode.commands.executeCommand('anvil.test.waiting');
                                token.onCancellationRequested(() => {
                                    vscode.commands.executeCommand('anvil.test.cancelled');
                                    resolve(undefined);
                                });
                            });
                        case 'broken':
                            throw new Error('it broke');
                        default:
                            return undefined;
                    }
                },
            },
            { label: 'Fixture Outline' },
        ),
    );
};
