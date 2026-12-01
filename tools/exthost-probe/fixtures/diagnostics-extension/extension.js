const vscode = require('vscode');

// Drives a diagnostic collection. The arguments are the paths of the resources it reports on.
exports.activate = (context) => {
    const collection = vscode.languages.createDiagnosticCollection('fixture');
    const range = (line) => new vscode.Range(line, 1, line, 4);
    const full = () => {
        const diagnostic = new vscode.Diagnostic(range(2), 'full', vscode.DiagnosticSeverity.Warning);
        diagnostic.source = 'fixture-source';
        diagnostic.code = { value: 42, target: vscode.Uri.parse('https://example.org/rule') };
        diagnostic.tags = [vscode.DiagnosticTag.Unnecessary, vscode.DiagnosticTag.Deprecated];
        return diagnostic;
    };
    const plain = (message, severity) => new vscode.Diagnostic(range(0), message, severity);
    context.subscriptions.push(
        collection,
        vscode.commands.registerCommand('anvil.diagnostics.set', (first, second) => {
            collection.set([
                [vscode.Uri.file(first), [full(), plain('error', vscode.DiagnosticSeverity.Error)]],
                [vscode.Uri.file(second), [plain('hint', vscode.DiagnosticSeverity.Hint)]],
            ]);
        }),
        vscode.commands.registerCommand('anvil.diagnostics.wholeLine', (first) => {
            collection.set(vscode.Uri.file(first), [
                new vscode.Diagnostic(new vscode.Range(1, 0, 1, Number.MAX_VALUE), 'whole', vscode.DiagnosticSeverity.Error),
            ]);
        }),
        vscode.commands.registerCommand('anvil.diagnostics.change', (first) => {
            collection.set(vscode.Uri.file(first), [plain('changed', vscode.DiagnosticSeverity.Information)]);
        }),
        vscode.commands.registerCommand('anvil.diagnostics.delete', (first) => {
            collection.delete(vscode.Uri.file(first));
        }),
        vscode.commands.registerCommand('anvil.diagnostics.clear', () => collection.clear()),
        vscode.commands.registerCommand('anvil.diagnostics.die', () => process.kill(process.pid, 'SIGKILL')),
    );
};
