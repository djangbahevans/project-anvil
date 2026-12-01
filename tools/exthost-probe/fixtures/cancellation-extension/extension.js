const vscode = require('vscode');

// A hover provider that waits for its cancellation token, and a quick pick that the extension
// cancels. They report to the editor through the commands anvil.test.providerStarted and
// anvil.test.providerCancelled, which the test registers.
exports.activate = (context) => {
    let pickSource;
    context.subscriptions.push(
        vscode.languages.registerHoverProvider({ pattern: '**' }, {
            provideHover: (document, position, token) => new Promise((resolve) => {
                vscode.commands.executeCommand('anvil.test.providerStarted', token.isCancellationRequested);
                token.onCancellationRequested(() => {
                    vscode.commands.executeCommand('anvil.test.providerCancelled');
                    resolve(undefined);
                });
            }),
        }),
        vscode.commands.registerCommand('anvil.cancellation.pick', async () => {
            pickSource = new vscode.CancellationTokenSource();
            return String(await vscode.window.showQuickPick(['one', 'two'], {}, pickSource.token));
        }),
        vscode.commands.registerCommand('anvil.cancellation.cancelPick', () => pickSource.cancel()),
    );
};
