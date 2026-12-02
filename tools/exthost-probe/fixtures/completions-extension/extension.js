const vscode = require('vscode');

// A completion provider for every document, which answers by the first word of the document, with
// `.` and `:` as its trigger characters. It tells the test what it was asked with the command
// anvil.test.asked, and a provider that waits tells it through anvil.test.waiting and
// anvil.test.cancelled.
exports.activate = (context) => {
    context.subscriptions.push(
        vscode.languages.registerCompletionItemProvider(
            { pattern: '**' },
            {
                provideCompletionItems: (document, position, token, completionContext) => {
                    vscode.commands.executeCommand('anvil.test.asked', completionContext.triggerKind, completionContext.triggerCharacter ?? null);
                    switch (document.getText().split(/\s/)[0]) {
                        case 'items': {
                            const plain = new vscode.CompletionItem('console', vscode.CompletionItemKind.Variable);
                            const full = new vscode.CompletionItem({ label: 'log', detail: '(x)' }, vscode.CompletionItemKind.Function);
                            full.detail = 'Function';
                            full.sortText = '0001';
                            full.filterText = 'logging';
                            full.preselect = true;
                            full.insertText = new vscode.SnippetString('log(${1:x})');
                            full.range = new vscode.Range(position.line, 6, position.line, 7);
                            const spaced = new vscode.CompletionItem('Map');
                            spaced.keepWhitespace = true;
                            spaced.insertText = 'Map\n  x';
                            spaced.range = { inserting: new vscode.Range(position.line, 6, position.line, position.character), replacing: new vscode.Range(position.line, 6, position.line, 10) };
                            const commanded = new vscode.CompletionItem('cmd');
                            commanded.command = { command: 'anvil.test.chosen', title: '' };
                            return [plain, full, spaced, commanded];
                        }
                        case 'incomplete':
                            return new vscode.CompletionList([new vscode.CompletionItem('partial')], true);
                        case 'empty':
                            return [];
                        case 'wait':
                            return new Promise((resolve) => {
                                vscode.commands.executeCommand('anvil.test.waiting');
                                token.onCancellationRequested(() => {
                                    vscode.commands.executeCommand('anvil.test.cancelled');
                                    resolve(new vscode.CompletionList([new vscode.CompletionItem('late')]));
                                });
                            });
                        case 'broken':
                            throw new Error('it broke');
                        default:
                            return undefined;
                    }
                },
                // A provider that resolves keeps the list that it gave until it is released, which
                // lets the test see whether it was.
                resolveCompletionItem: (item) => {
                    item.detail = 'resolved ' + item.label;
                    return item;
                },
            },
            '.',
            ':',
        ),
    );
};
