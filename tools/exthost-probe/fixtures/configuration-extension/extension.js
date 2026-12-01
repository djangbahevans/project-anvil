const vscode = require('vscode');

// Reports what an extension reads from the configuration, and what each change event says it
// affects.
exports.activate = (context) => {
    const read = () => {
        const own = vscode.workspace.getConfiguration('anvilFixture');
        const editor = vscode.workspace.getConfiguration('editor');
        const python = vscode.workspace.getConfiguration('editor', { languageId: 'python' });
        return {
            greeting: own.get('greeting') ?? null,
            userGreeting: own.inspect('greeting')?.globalValue ?? null,
            limits: own.get('limits') ?? null,
            enabled: own.get('enabled') ?? null,
            tabSize: editor.get('tabSize') ?? null,
            insertSpaces: editor.get('insertSpaces') ?? null,
            pythonTabSize: python.get('tabSize') ?? null,
        };
    };
    const changes = [];
    context.subscriptions.push(
        vscode.workspace.onDidChangeConfiguration((event) => {
            changes.push({
                section: event.affectsConfiguration('anvilFixture'),
                greeting: event.affectsConfiguration('anvilFixture.greeting'),
                tabSize: event.affectsConfiguration('editor.tabSize'),
                pythonTabSize: event.affectsConfiguration('editor.tabSize', { languageId: 'python' }),
                insertSpaces: event.affectsConfiguration('editor.insertSpaces'),
                read: read(),
            });
        }),
        vscode.commands.registerCommand('anvil.configuration.report', read),
        vscode.commands.registerCommand('anvil.configuration.changes', () => changes),
    );
};
