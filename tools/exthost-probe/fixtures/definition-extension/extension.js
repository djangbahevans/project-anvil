const vscode = require('vscode');

// A definition provider for every document, which answers by the word at the position. A provider
// that waits tells the test through the commands anvil.test.waiting and anvil.test.cancelled.
exports.activate = (context) => {
    context.subscriptions.push(
        vscode.commands.registerCommand('anvil.definition.die', () => process.kill(process.pid, 'SIGKILL')),
    );
    const target = vscode.Uri.file('/definitions/target.ts');
    const at = (line, from, to) => new vscode.Range(line, from, line, to);
    context.subscriptions.push(
        vscode.languages.registerDefinitionProvider({ pattern: '**' }, {
            provideDefinition: (document, position, token) => {
                const range = document.getWordRangeAtPosition(position);
                switch (range && document.getText(range)) {
                    case 'self':
                        return new vscode.Location(document.uri, at(1, 1, 3));
                    case 'single':
                        return new vscode.Location(target, at(3, 4, 10));
                    case 'link':
                        return [
                            {
                                originSelectionRange: range,
                                targetUri: target,
                                targetRange: at(10, 0, 20),
                                targetSelectionRange: at(10, 9, 13),
                            },
                        ];
                    case 'many':
                        return [
                            new vscode.Location(target, at(1, 0, 5)),
                            new vscode.Location(vscode.Uri.file('/definitions/other.ts'), at(2, 0, 3)),
                        ];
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
        }),
    );
};
