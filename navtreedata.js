/*
 @licstart  The following is the entire license notice for the JavaScript code in this file.

 The MIT License (MIT)

 Copyright (C) 1997-2020 by Dimitri van Heesch

 Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 and associated documentation files (the "Software"), to deal in the Software without restriction,
 including without limitation the rights to use, copy, modify, merge, publish, distribute,
 sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:

 The above copyright notice and this permission notice shall be included in all copies or
 substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 @licend  The above is the entire license notice for the JavaScript code in this file
*/
var NAVTREE =
[
  [ "json-gen-c", "index.html", [
    [ "Highlights", "index.html#autotoc_md1", null ],
    [ "Contents", "index.html#autotoc_md2", null ],
    [ "Benchmark", "index.html#autotoc_md3", null ],
    [ "Build and Install", "index.html#autotoc_md4", [
      [ "GNU Make (Default)", "index.html#autotoc_md5", null ],
      [ "CMake (Linux, macOS, Windows MSVC / MinGW)", "index.html#autotoc_md6", null ],
      [ "Meson", "index.html#autotoc_md7", null ],
      [ "Package Managers", "index.html#autotoc_md8", null ]
    ] ],
    [ "Quick Start", "index.html#autotoc_md9", [
      [ "1. Define a Schema (<span class=\"tt\">person.json-gen-c</span>)", "index.html#autotoc_md10", null ],
      [ "2. Generate Standalone C Code", "index.html#autotoc_md11", null ],
      [ "3. Use and Compile Anywhere", "index.html#autotoc_md12", null ]
    ] ],
    [ "Schema Language Reference", "index.html#autotoc_md13", [
      [ "Supported Types", "index.html#autotoc_md14", null ],
      [ "Modifiers, Annotations &amp; Defaults", "index.html#autotoc_md15", null ],
      [ "Tagged Unions (<span class=\"tt\">oneof</span>)", "index.html#autotoc_md16", null ]
    ] ],
    [ "Generated C API", "index.html#autotoc_md17", [
      [ "JSON Functions", "index.html#autotoc_md18", null ],
      [ "Selective Unmarshal (Top-Level &amp; Deep Nested)", "index.html#autotoc_md19", null ],
      [ "Custom Allocators", "index.html#autotoc_md20", null ]
    ] ],
    [ "Multi-Format &amp; Cross-Language Targets", "index.html#autotoc_md21", [
      [ "MessagePack &amp; CBOR Binary Formats", "index.html#autotoc_md22", null ],
      [ "C++17 RAII Wrapper (<span class=\"tt\">--cpp-wrapper</span>)", "index.html#autotoc_md23", null ],
      [ "Rust <span class=\"tt\">serde</span> Module (<span class=\"tt\">--rust</span>)", "index.html#autotoc_md24", null ],
      [ "Go <span class=\"tt\">encoding/json</span> Package (<span class=\"tt\">--go</span>)", "index.html#autotoc_md25", null ]
    ] ],
    [ "CLI Reference", "index.html#autotoc_md26", null ],
    [ "Editor &amp; LSP Support", "index.html#autotoc_md27", [
      [ "VS Code Extension", "index.html#autotoc_md28", null ],
      [ "Other Editors", "index.html#autotoc_md29", null ]
    ] ],
    [ "More Resources", "index.html#autotoc_md30", null ],
    [ "License", "index.html#autotoc_md31", null ],
    [ "Changelog", "md_CHANGELOG.html", [
      [ "[1.2.0] - 2026-12-25", "md_CHANGELOG.html#autotoc_md33", [
        [ "Highlights", "md_CHANGELOG.html#autotoc_md34", null ],
        [ "New Features", "md_CHANGELOG.html#autotoc_md35", null ],
        [ "Bug Fixes", "md_CHANGELOG.html#autotoc_md36", null ],
        [ "Security &amp; Hardening", "md_CHANGELOG.html#autotoc_md37", null ],
        [ "Build System, CI, Packaging &amp; Documentation", "md_CHANGELOG.html#autotoc_md38", null ]
      ] ],
      [ "[1.1.3] and earlier", "md_CHANGELOG.html#autotoc_md39", null ]
    ] ],
    [ "Build System", "md_BUILD__SYSTEM.html", [
      [ "GNU Make (Default)", "md_BUILD__SYSTEM.html#autotoc_md41", [
        [ "Useful Targets", "md_BUILD__SYSTEM.html#autotoc_md42", null ]
      ] ],
      [ "CMake", "md_BUILD__SYSTEM.html#autotoc_md43", [
        [ "Building and Testing", "md_BUILD__SYSTEM.html#autotoc_md44", null ],
        [ "Installing", "md_BUILD__SYSTEM.html#autotoc_md45", null ],
        [ "Using from a Downstream CMake Project", "md_BUILD__SYSTEM.html#autotoc_md46", null ],
        [ "pkg-config", "md_BUILD__SYSTEM.html#autotoc_md47", null ]
      ] ],
      [ "Meson", "md_BUILD__SYSTEM.html#autotoc_md48", null ],
      [ "Requirements Summary", "md_BUILD__SYSTEM.html#autotoc_md49", null ]
    ] ],
    [ "Contributing to json-gen-c", "md_CONTRIBUTING.html", [
      [ "Development Setup", "md_CONTRIBUTING.html#autotoc_md51", null ],
      [ "Coding Guidelines", "md_CONTRIBUTING.html#autotoc_md52", null ],
      [ "Version Sync Checklist (Maintainers)", "md_CONTRIBUTING.html#autotoc_md53", null ],
      [ "Pull Request Checklist", "md_CONTRIBUTING.html#autotoc_md54", null ]
    ] ],
    [ "Copy and Move API Proposal", "md_doc_2copy-move-proposal.html", [
      [ "Status", "md_doc_2copy-move-proposal.html#autotoc_md56", null ],
      [ "Summary", "md_doc_2copy-move-proposal.html#autotoc_md57", null ],
      [ "Motivation", "md_doc_2copy-move-proposal.html#autotoc_md58", null ],
      [ "Goals", "md_doc_2copy-move-proposal.html#autotoc_md59", null ],
      [ "Non-Goals", "md_doc_2copy-move-proposal.html#autotoc_md60", null ],
      [ "Proposed API", "md_doc_2copy-move-proposal.html#autotoc_md61", null ],
      [ "Generated Usage", "md_doc_2copy-move-proposal.html#autotoc_md62", null ],
      [ "Behavioral Contract", "md_doc_2copy-move-proposal.html#autotoc_md63", [
        [ "Preconditions", "md_doc_2copy-move-proposal.html#autotoc_md64", null ],
        [ "Common Rules", "md_doc_2copy-move-proposal.html#autotoc_md65", null ],
        [ "Copy Semantics", "md_doc_2copy-move-proposal.html#autotoc_md66", null ],
        [ "Move Semantics", "md_doc_2copy-move-proposal.html#autotoc_md67", null ],
        [ "Failure Semantics", "md_doc_2copy-move-proposal.html#autotoc_md68", null ]
      ] ],
      [ "Why Not Use Field Masks for Copy", "md_doc_2copy-move-proposal.html#autotoc_md69", [
        [ "1. The Current API Is Parse-Oriented", "md_doc_2copy-move-proposal.html#autotoc_md70", null ],
        [ "2. Nested Selection Is Too Heavy for a Default Object API", "md_doc_2copy-move-proposal.html#autotoc_md71", null ],
        [ "3. Merge Is a Separate Semantics Problem", "md_doc_2copy-move-proposal.html#autotoc_md72", null ]
      ] ],
      [ "Alternatives Considered", "md_doc_2copy-move-proposal.html#autotoc_md73", [
        [ "Reuse marshal/unmarshal round-trip in generated C APIs", "md_doc_2copy-move-proposal.html#autotoc_md74", null ],
        [ "Add <span class=\"tt\">*_copy_selected()</span> and <span class=\"tt\">*_move_selected()</span> first", "md_doc_2copy-move-proposal.html#autotoc_md75", null ],
        [ "Leave move source in init-equivalent state", "md_doc_2copy-move-proposal.html#autotoc_md76", null ]
      ] ],
      [ "Implementation Plan", "md_doc_2copy-move-proposal.html#autotoc_md77", [
        [ "Phase 1: Finalize Contract", "md_doc_2copy-move-proposal.html#autotoc_md78", null ],
        [ "Phase 2: Add Generator Entry Points", "md_doc_2copy-move-proposal.html#autotoc_md79", null ],
        [ "Phase 3: Introduce Field-Level Emit Helpers", "md_doc_2copy-move-proposal.html#autotoc_md80", null ],
        [ "Phase 4: Implement Complex Resource Paths", "md_doc_2copy-move-proposal.html#autotoc_md81", null ],
        [ "Phase 5: Add Focused Tests", "md_doc_2copy-move-proposal.html#autotoc_md82", null ],
        [ "Phase 6: Update the C++ Wrapper", "md_doc_2copy-move-proposal.html#autotoc_md83", null ],
        [ "Phase 7: Document the New API", "md_doc_2copy-move-proposal.html#autotoc_md84", null ]
      ] ],
      [ "Test Plan", "md_doc_2copy-move-proposal.html#autotoc_md85", null ],
      [ "Deferred Work", "md_doc_2copy-move-proposal.html#autotoc_md86", null ]
    ] ],
    [ "Schema Evolution Guide", "md_doc_2schema-evolution.html", [
      [ "Overview", "md_doc_2schema-evolution.html#autotoc_md88", null ],
      [ "Forward Compatibility (Already Built-In)", "md_doc_2schema-evolution.html#autotoc_md89", null ],
      [ "Backward Compatibility", "md_doc_2schema-evolution.html#autotoc_md90", null ],
      [ "Safe Changes", "md_doc_2schema-evolution.html#autotoc_md91", null ],
      [ "Breaking Changes", "md_doc_2schema-evolution.html#autotoc_md92", null ],
      [ "Migration Patterns", "md_doc_2schema-evolution.html#autotoc_md93", [
        [ "Renaming a Field", "md_doc_2schema-evolution.html#autotoc_md94", null ],
        [ "Soft-Removing a Field", "md_doc_2schema-evolution.html#autotoc_md95", null ],
        [ "Adding a Required Field to Existing Data", "md_doc_2schema-evolution.html#autotoc_md96", null ],
        [ "Widening a Numeric Type", "md_doc_2schema-evolution.html#autotoc_md97", null ]
      ] ],
      [ "The <span class=\"tt\">@deprecated</span> Annotation", "md_doc_2schema-evolution.html#autotoc_md98", [
        [ "Syntax", "md_doc_2schema-evolution.html#autotoc_md99", null ],
        [ "Behavior", "md_doc_2schema-evolution.html#autotoc_md100", null ],
        [ "Generated Code Example", "md_doc_2schema-evolution.html#autotoc_md101", null ]
      ] ],
      [ "Best Practices", "md_doc_2schema-evolution.html#autotoc_md102", null ],
      [ "See Also", "md_doc_2schema-evolution.html#autotoc_md103", null ]
    ] ],
    [ "Getting Started with json-gen-c", "md_docs_2GETTING__STARTED.html", [
      [ "Prerequisites", "md_docs_2GETTING__STARTED.html#autotoc_md105", null ],
      [ "1. Build and Install", "md_docs_2GETTING__STARTED.html#autotoc_md106", null ],
      [ "2. Write a Schema", "md_docs_2GETTING__STARTED.html#autotoc_md107", null ],
      [ "3. Generate Standalone C Code", "md_docs_2GETTING__STARTED.html#autotoc_md108", null ],
      [ "4. Use the Generated API", "md_docs_2GETTING__STARTED.html#autotoc_md109", null ],
      [ "5. Going Further", "md_docs_2GETTING__STARTED.html#autotoc_md110", null ],
      [ "6. Learn More", "md_docs_2GETTING__STARTED.html#autotoc_md111", null ]
    ] ],
    [ "Data Structures", "annotated.html", [
      [ "Data Structures", "annotated.html", "annotated_dup" ],
      [ "Data Structure Index", "classes.html", null ],
      [ "Data Fields", "functions.html", [
        [ "All", "functions.html", null ],
        [ "Variables", "functions_vars.html", null ]
      ] ]
    ] ],
    [ "Files", "files.html", [
      [ "File List", "files.html", "files_dup" ],
      [ "Globals", "globals.html", [
        [ "All", "globals.html", null ],
        [ "Functions", "globals_func.html", null ],
        [ "Typedefs", "globals_type.html", null ],
        [ "Enumerations", "globals_enum.html", null ],
        [ "Enumerator", "globals_eval.html", null ],
        [ "Macros", "globals_defs.html", null ]
      ] ]
    ] ]
  ] ]
];

var NAVTREEINDEX =
[
"annotated.html",
"sstr_8c.html#aadff88bf80c9a1d4b2911f9f19aceb03"
];

var SYNCONMSG = 'click to disable panel synchronization';
var SYNCOFFMSG = 'click to enable panel synchronization';
var LISTOFALLMEMBERS = 'List of all members';