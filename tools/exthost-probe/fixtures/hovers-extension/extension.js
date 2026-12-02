const vscode = require('vscode');

// A hover provider for every document, which answers by the first word of the document. It tells
// the test what it was asked with the command anvil.test.asked, and a provider that waits tells it
// through anvil.test.waiting and anvil.test.cancelled.
exports.activate = (context) => {
    context.subscriptions.push(
        vscode.languages.registerHoverProvider(
            { pattern: '**' },
            {
                provideHover: (document, position, token) => {
                    vscode.commands.executeCommand('anvil.test.asked', position.line, position.character);
                    switch (document.getText().split(/\s/)[0]) {
                        case 'words':
                            return new vscode.Hover([
                                new vscode.MarkdownString('**bold** and `code`'),
                                { language: 'ts', value: 'let a: number' },
                                'plain *text*',
                            ]);
                        case 'ranged':
                            return new vscode.Hover('with a range', new vscode.Range(position.line, 1, position.line, 3));
                        case 'empty':
                            return new vscode.Hover([]);
                        case 'wait':
                            return new Promise((resolve) => {
                                vscode.commands.executeCommand('anvil.test.waiting');
                                token.onCancellationRequested(() => {
                                    vscode.commands.executeCommand('anvil.test.cancelled');
                                    resolve(new vscode.Hover('late'));
                                });
                            });
                        case 'broken':
                            throw new Error('it broke');
                        default:
                            return undefined;
                    }
                },
            },
        ),
    );
};
