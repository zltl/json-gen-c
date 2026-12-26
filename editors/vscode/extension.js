// extension.js - VS Code extension entry point for json-gen-c language server
'use strict';

const { LanguageClient, TransportKind } = require('vscode-languageclient/node');
const vscode = require('vscode');

let client;

function activate(context) {
    const config = vscode.workspace.getConfiguration('json-gen-c');
    const serverPath = config.get('serverPath', 'json-gen-c');

    const watcher = vscode.workspace.createFileSystemWatcher('**/*.json-gen-c');
    context.subscriptions.push(watcher);

    const serverOptions = {
        command: serverPath,
        args: ['--lsp'],
        transport: TransportKind.stdio
    };

    const clientOptions = {
        documentSelector: [
            { scheme: 'file', language: 'json-gen-c' },
            { scheme: 'untitled', language: 'json-gen-c' }
        ],
        synchronize: {
            fileEvents: watcher
        }
    };

    client = new LanguageClient(
        'json-gen-c',
        'json-gen-c Language Server',
        serverOptions,
        clientOptions
    );

    context.subscriptions.push(client);
    client.start().catch((err) => {
        vscode.window.showErrorMessage(
            `Failed to start json-gen-c language server ("${serverPath}"): ${err.message}`
        );
    });
}

function deactivate() {
    if (client) {
        return client.stop();
    }
    return undefined;
}

module.exports = { activate, deactivate };
