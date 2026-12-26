# json-gen-c VS Code Extension

Syntax highlighting, real-time syntax and semantic diagnostics, hover documentation, go-to-definition, document outline, and code completion for `.json-gen-c` schema definition files.

## Features

- **Syntax highlighting** for the complete schema language:
  - Keywords: `struct`, `enum`, `oneof`, `optional`, `nullable`
  - Builtin types: `int`, `long`, `float`, `double`, `bool`, `sstr_t`, `int8_t`..`uint64_t`
  - Annotations: `@json "alias"`, `@tag "field"`, `@deprecated`
  - `#include "..."` and `#include <...>` directives
  - `map<sstr_t, V>` generic syntax (with builtin or user-defined value types)
  - Dynamic and fixed-size arrays (`[]`, `[N]`), default values, comments, strings, and numbers
  - User-defined type references (including Allman brace style and camelCase names)

- **Language Server (`json-gen-c --lsp`)**:
  - Real-time syntax **and semantic** diagnostics (undefined types, duplicate fields/JSON keys, invalid default values, by-value cycles)
  - **Hover** documentation for builtin types, structs, enums, and oneofs (with member/variant summaries)
  - **Go to Definition** (`F12`) for referenced structs, enums, and oneofs (including across `#include`d files)
  - **Document Symbols** (`Ctrl+Shift+O`) outline for structs, fields, enums, enum values, oneofs, and variants
  - **Code Completion** for keywords, builtin types, annotations, and user-defined types in scope
  - Full **multi-document** and `untitled` buffer support

- **Language configuration**:
  - Bracket matching and auto-closing (`{}`, `[]`, `<>`, `""`)
  - Comment toggling (`Ctrl+/` for line, `Shift+Alt+A` for block)
  - Code folding on braces (`{` ... `}`)
  - Auto-indentation

## Install

### Prerequisites

The language server requires the `json-gen-c` binary (v1.2.0+) to be installed and available in your `PATH`, or configured via the `json-gen-c.serverPath` setting.

Install the extension's npm dependencies:

```sh
cd editors/vscode
npm install
```

### Method 1: Symlink (development)

```sh
# From the repository root
cd editors/vscode && npm install && cd ../..
ln -s "$(pwd)/editors/vscode" ~/.vscode/extensions/json-gen-c
```

Restart VS Code. The extension activates automatically for `.json-gen-c` files.

### Method 2: Copy

```sh
cd editors/vscode && npm install
cp -r editors/vscode ~/.vscode/extensions/json-gen-c
```

Restart VS Code.

### Method 3: Package `.vsix`

```sh
cd editors/vscode
npm install
npx @vscode/vsce package
code --install-extension json-gen-c-1.2.0.vsix
```

## Configuration

| Setting | Default | Description |
|---------|---------|-------------|
| `json-gen-c.serverPath` | `"json-gen-c"` | Path to the `json-gen-c` executable (must support `--lsp`) |

## License

Same as the parent project (GPL-3.0).
