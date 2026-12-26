#!/usr/bin/env python3
"""
Integration tests for the json-gen-c LSP server.

Launches the server via `json-gen-c --lsp` and verifies
initialize, diagnostics, completion, and shutdown responses.
"""

import json
import os
import subprocess
import sys

PASS = 0
FAIL = 0
SERVER_PATH = None


def find_server():
    """Locate the json-gen-c binary."""
    env_server = os.environ.get('JSON_GEN_C_LSP_TEST_SERVER')
    if env_server:
        return os.path.abspath(env_server)

    root_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
    exe_suffix = '.exe' if os.name == 'nt' else ''
    candidates = [
        os.path.join(root_dir, 'build', 'bin', f'json-gen-c{exe_suffix}'),
        os.path.join(root_dir, 'build', f'json-gen-c{exe_suffix}'),
        os.path.join(root_dir, 'build', 'Release', f'json-gen-c{exe_suffix}'),
        os.path.join(root_dir, 'build', 'Debug', f'json-gen-c{exe_suffix}'),
    ]
    for c in candidates:
        if os.path.isfile(c) and os.access(c, os.X_OK):
            return os.path.abspath(c)
    return f'json-gen-c{exe_suffix}'  # hope it's in PATH


class LSPClient:
    def __init__(self, server_path):
        self.proc = subprocess.Popen(
            [server_path, '--lsp'],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

    def send(self, msg):
        body = json.dumps(msg).encode()
        header = 'Content-Length: {}\r\n\r\n'.format(len(body)).encode()
        self.proc.stdin.write(header + body)
        self.proc.stdin.flush()

    def recv(self):
        line = b''
        while True:
            ch = self.proc.stdout.read(1)
            if not ch:
                return None
            line += ch
            if line.endswith(b'\r\n\r\n'):
                break
        for part in line.decode().split('\r\n'):
            if part.startswith('Content-Length:'):
                length = int(part.split(':')[1].strip())
                body = self.proc.stdout.read(length)
                return json.loads(body)
        return None

    def close(self):
        try:
            self.send({'jsonrpc': '2.0', 'id': 9999, 'method': 'shutdown', 'params': {}})
            self.recv()
            self.send({'jsonrpc': '2.0', 'method': 'exit'})
        except (BrokenPipeError, OSError):
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        return self.proc.returncode


def check(label, condition):
    global PASS, FAIL
    if condition:
        PASS += 1
        print(f'  PASS: {label}')
    else:
        FAIL += 1
        print(f'  FAIL: {label}')


def test_initialize():
    print('Test: initialize handshake')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    resp = c.recv()
    check('response has result', resp and 'result' in resp)
    check('has capabilities', 'capabilities' in resp.get('result', {}))
    caps = resp['result']['capabilities']
    check('textDocumentSync', 'textDocumentSync' in caps)
    check('completionProvider', 'completionProvider' in caps)
    check('hoverProvider', caps.get('hoverProvider') is True)
    check('serverInfo name', resp['result'].get('serverInfo', {}).get('name') == 'json-gen-c-lsp')
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_diagnostics_error():
    print('Test: diagnostics for invalid schema')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()
    c.send({'jsonrpc': '2.0', 'method': 'initialized', 'params': {}})

    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {
            'uri': 'file:///test.json-gen-c',
            'languageId': 'json-gen-c',
            'version': 1,
            'text': 'struct Foo { invalid_syntax }'
        }
    }})
    diag = c.recv()
    check('is publishDiagnostics', diag and diag.get('method') == 'textDocument/publishDiagnostics')
    diags = diag.get('params', {}).get('diagnostics', [])
    check('has at least one diagnostic', len(diags) > 0)
    if diags:
        check('severity is error (1)', diags[0].get('severity') == 1)
        check('source is json-gen-c', diags[0].get('source') == 'json-gen-c')
        check('has message', len(diags[0].get('message', '')) > 0)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_diagnostics_valid():
    print('Test: diagnostics for valid schema')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {
            'uri': 'file:///valid.json-gen-c',
            'languageId': 'json-gen-c',
            'version': 1,
            'text': 'struct Foo {\n    int x;\n    sstr_t name;\n};'
        }
    }})
    diag = c.recv()
    diags = diag.get('params', {}).get('diagnostics', [])
    check('no diagnostics for valid schema', len(diags) == 0)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_diagnostics_update():
    print('Test: diagnostics update on didChange')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    # Open with error
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {
            'uri': 'file:///update.json-gen-c',
            'languageId': 'json-gen-c',
            'version': 1,
            'text': 'struct Bad {'
        }
    }})
    diag1 = c.recv()
    d1 = diag1.get('params', {}).get('diagnostics', [])
    check('error on initial open', len(d1) > 0)

    # Fix the error
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didChange', 'params': {
        'textDocument': {'uri': 'file:///update.json-gen-c', 'version': 2},
        'contentChanges': [{'text': 'struct Fixed {\n    int x;\n};'}]
    }})
    diag2 = c.recv()
    d2 = diag2.get('params', {}).get('diagnostics', [])
    check('no errors after fix', len(d2) == 0)

    rc = c.close()
    check('clean shutdown', rc == 0)


def test_completion():
    print('Test: textDocument/completion')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    c.send({'jsonrpc': '2.0', 'id': 2, 'method': 'textDocument/completion', 'params': {
        'textDocument': {'uri': 'file:///test.json-gen-c'},
        'position': {'line': 0, 'character': 0}
    }})
    resp = c.recv()
    items = resp.get('result', [])
    labels = [it['label'] for it in items]
    check('has struct completion', 'struct' in labels)
    check('has enum completion', 'enum' in labels)
    check('has oneof completion', 'oneof' in labels)
    check('has int type', 'int' in labels)
    check('has sstr_t type', 'sstr_t' in labels)
    check('has @json annotation', '@json' in labels)
    check('has @deprecated annotation', '@deprecated' in labels)
    check('has optional modifier', 'optional' in labels)
    check('has map keyword', 'map' in labels)
    check('has #include directive', '#include' in labels)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_hover():
    print('Test: textDocument/hover')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    c.send({'jsonrpc': '2.0', 'id': 2, 'method': 'textDocument/hover', 'params': {
        'textDocument': {'uri': 'file:///test.json-gen-c'},
        'position': {'line': 0, 'character': 0}
    }})
    resp = c.recv()
    # Currently returns null (placeholder), just check it responds
    check('hover returns response', resp is not None and 'result' in resp)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_unknown_method():
    print('Test: unknown method returns error')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    c.send({'jsonrpc': '2.0', 'id': 2, 'method': 'nonexistent/method', 'params': {}})
    resp = c.recv()
    check('returns error response', resp is not None and 'error' in resp)
    check('error code is -32601', resp.get('error', {}).get('code') == -32601)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_didclose_clears():
    print('Test: didClose clears diagnostics')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    # Open with error
    uri = 'file:///close_test.json-gen-c'
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {
            'uri': uri,
            'languageId': 'json-gen-c',
            'version': 1,
            'text': 'struct Bad {'
        }
    }})
    c.recv()  # consume error diagnostics

    # Close
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didClose', 'params': {
        'textDocument': {'uri': uri}
    }})
    diag = c.recv()
    d = diag.get('params', {}).get('diagnostics', [])
    check('diagnostics cleared on close', len(d) == 0)
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_semantic_diagnostics():
    print('Test: semantic diagnostics for undefined type')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    c.recv()

    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {
            'uri': 'file:///semantic.json-gen-c',
            'languageId': 'json-gen-c',
            'version': 1,
            'text': 'struct Broken {\n    MissingType field;\n};'
        }
    }})
    diag = c.recv()
    diags = diag.get('params', {}).get('diagnostics', [])
    check('reports semantic error for undefined type', len(diags) > 0)
    if diags:
        check('semantic error mentions MissingType', 'MissingType' in diags[0].get('message', ''))
    rc = c.close()
    check('clean shutdown', rc == 0)


def test_hover_definition_symbols_and_completion():
    print('Test: hover, definition, documentSymbol, and user-type completion')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
    init = c.recv()
    caps = init['result']['capabilities']
    check('definitionProvider capability', caps.get('definitionProvider') is True)
    check('documentSymbolProvider capability', caps.get('documentSymbolProvider') is True)

    uri = 'file:///rich.json-gen-c'
    doc = (
        'enum Role { ADMIN, USER };\n'
        'struct Addr {\n'
        '    sstr_t city;\n'
        '};\n'
        'struct Person {\n'
        '    sstr_t name;\n'
        '    Role role;\n'
        '    Addr home;\n'
        '};\n'
    )
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {'uri': uri, 'languageId': 'json-gen-c', 'version': 1, 'text': doc}
    }})
    diag = c.recv()
    check('valid rich schema has 0 diagnostics', len(diag.get('params', {}).get('diagnostics', [])) == 0)

    # Hover on builtin sstr_t (line 5, col 5)
    c.send({'jsonrpc': '2.0', 'id': 10, 'method': 'textDocument/hover', 'params': {
        'textDocument': {'uri': uri}, 'position': {'line': 5, 'character': 5}
    }})
    h1 = c.recv()
    v1 = (h1.get('result') or {}).get('contents', {}).get('value', '')
    check('hover on sstr_t returns docs', 'sstr_t' in v1)

    # Hover on user type Addr (line 7, col 5)
    c.send({'jsonrpc': '2.0', 'id': 11, 'method': 'textDocument/hover', 'params': {
        'textDocument': {'uri': uri}, 'position': {'line': 7, 'character': 5}
    }})
    h2 = c.recv()
    v2 = (h2.get('result') or {}).get('contents', {}).get('value', '')
    check('hover on Addr mentions struct Addr and city', 'Addr' in v2 and 'city' in v2)

    # Go-to-definition on Addr (line 7, col 5) -> line 1
    c.send({'jsonrpc': '2.0', 'id': 12, 'method': 'textDocument/definition', 'params': {
        'textDocument': {'uri': uri}, 'position': {'line': 7, 'character': 5}
    }})
    dresp = c.recv()
    loc = dresp.get('result')
    check('definition resolves Addr to line 1',
          isinstance(loc, dict) and loc.get('uri') == uri and
          loc.get('range', {}).get('start', {}).get('line') == 1)

    # Document symbols
    c.send({'jsonrpc': '2.0', 'id': 13, 'method': 'textDocument/documentSymbol', 'params': {
        'textDocument': {'uri': uri}
    }})
    sresp = c.recv()
    syms = sresp.get('result', [])
    sym_names = [s.get('name') for s in syms]
    check('documentSymbol contains Role, Addr, Person',
          'Role' in sym_names and 'Addr' in sym_names and 'Person' in sym_names)

    # Completion includes user types
    c.send({'jsonrpc': '2.0', 'id': 14, 'method': 'textDocument/completion', 'params': {
        'textDocument': {'uri': uri}, 'position': {'line': 6, 'character': 4}
    }})
    cresp = c.recv()
    labels = [it['label'] for it in cresp.get('result', [])]
    check('completion includes user types Addr and Role', 'Addr' in labels and 'Role' in labels)

    rc = c.close()
    check('clean shutdown', rc == 0)


def test_multidoc_and_jsonrpc_ids():
    print('Test: multi-document isolation, string/zero IDs, and parse error')
    c = LSPClient(SERVER_PATH)
    c.send({'jsonrpc': '2.0', 'id': 'init-str', 'method': 'initialize', 'params': {}})
    resp = c.recv()
    check('echoes string request ID', resp and resp.get('id') == 'init-str')

    # Zero request ID
    c.send({'jsonrpc': '2.0', 'id': 0, 'method': 'textDocument/completion', 'params': {
        'textDocument': {'uri': 'file:///none.json-gen-c'}, 'position': {'line': 0, 'character': 0}
    }})
    resp0 = c.recv()
    check('echoes zero request ID', resp0 and resp0.get('id') == 0 and 'result' in resp0)

    # Open two docs simultaneously
    uri_a = 'file:///doc_a.json-gen-c'
    uri_b = 'file:///doc_b.json-gen-c'
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {'uri': uri_a, 'languageId': 'json-gen-c', 'version': 1, 'text': 'struct Alpha { int a; };'}
    }})
    c.recv()
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didOpen', 'params': {
        'textDocument': {'uri': uri_b, 'languageId': 'json-gen-c', 'version': 1, 'text': 'struct Beta { int b; };'}
    }})
    c.recv()

    # Close doc A, verify doc B still resolves symbols
    c.send({'jsonrpc': '2.0', 'method': 'textDocument/didClose', 'params': {
        'textDocument': {'uri': uri_a}
    }})
    c.recv()
    c.send({'jsonrpc': '2.0', 'id': 20, 'method': 'textDocument/documentSymbol', 'params': {
        'textDocument': {'uri': uri_b}
    }})
    sb = c.recv()
    b_names = [s.get('name') for s in sb.get('result', [])]
    check('doc B intact after closing doc A', 'Beta' in b_names and 'Alpha' not in b_names)

    # Malformed JSON triggers -32700 parse error without crashing server
    bad_body = b'{invalid json'
    c.proc.stdin.write(f'Content-Length: {len(bad_body)}\r\n\r\n'.encode() + bad_body)
    c.proc.stdin.flush()
    err = c.recv()
    check('malformed JSON returns -32700', err and err.get('error', {}).get('code') == -32700)

    rc = c.close()
    check('clean shutdown after parse error', rc == 0)


if __name__ == '__main__':
    SERVER_PATH = find_server()
    print(f'Using server: {SERVER_PATH}\n')

    test_initialize()
    test_diagnostics_error()
    test_diagnostics_valid()
    test_diagnostics_update()
    test_completion()
    test_hover()
    test_unknown_method()
    test_didclose_clears()
    test_semantic_diagnostics()
    test_hover_definition_symbols_and_completion()
    test_multidoc_and_jsonrpc_ids()

    print(f'\n{"=" * 40}')
    print(f'Results: {PASS} passed, {FAIL} failed')
    sys.exit(1 if FAIL > 0 else 0)
