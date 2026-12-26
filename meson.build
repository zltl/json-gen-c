project('json-gen-c', 'c',
    version: '1.2.0',
    license: 'GPL-3.0-or-later',
    default_options: [
        'c_std=c11',
        'warning_level=2',
        'werror=true',
    ],
)

cc = meson.get_compiler('c')

if host_machine.system() == 'windows'
    thread_dep = dependency('', required: false)
else
    thread_dep = dependency('threads')
endif

xxd = find_program('xxd', required: true)

if cc.get_id() == 'msvc'
    add_project_arguments('/utf-8', '-D_CRT_SECURE_NO_WARNINGS', language: 'c')
else
    if cc.has_argument('-Wno-unused-result')
        add_project_arguments('-Wno-unused-result', language: 'c')
    endif
endif

add_project_arguments(
    '-DJSON_GEN_C_VERSION="' + meson.project_version() + '"',
    language: 'c',
)

#==============================================================================
# Generate embedded code arrays via xxd
#==============================================================================

gencode_inc_dir = meson.current_build_dir()

extra_codes_inc = custom_target('extra_codes_inc',
    output: 'extra_codes.inc',
    input: [
        'src/gencode/codes/json_parse.c',
        'src/gencode/codes/json_parse.h',
    ],
    command: [
        'sh', '-c',
        'cd "@0@/src/gencode/codes" && "@1@" -i json_parse.c > "@2@/extra_codes.inc" && "@1@" -i json_parse.h >> "@2@/extra_codes.inc"'.format(
            meson.project_source_root(), xxd.full_path(), gencode_inc_dir),
    ],
)

extra_codes_msgpack_inc = custom_target('extra_codes_msgpack_inc',
    output: 'extra_codes_msgpack.inc',
    input: [
        'src/gencode/codes/msgpack_codec.c',
        'src/gencode/codes/msgpack_codec.h',
    ],
    command: [
        'sh', '-c',
        'cd "@0@/src/gencode/codes" && "@1@" -i msgpack_codec.c > "@2@/extra_codes_msgpack.inc" && "@1@" -i msgpack_codec.h >> "@2@/extra_codes_msgpack.inc"'.format(
            meson.project_source_root(), xxd.full_path(), gencode_inc_dir),
    ],
)

extra_codes_cbor_inc = custom_target('extra_codes_cbor_inc',
    output: 'extra_codes_cbor.inc',
    input: [
        'src/gencode/codes/cbor_codec.c',
        'src/gencode/codes/cbor_codec.h',
    ],
    command: [
        'sh', '-c',
        'cd "@0@/src/gencode/codes" && "@1@" -i cbor_codec.c > "@2@/extra_codes_cbor.inc" && "@1@" -i cbor_codec.h >> "@2@/extra_codes_cbor.inc"'.format(
            meson.project_source_root(), xxd.full_path(), gencode_inc_dir),
    ],
)

extra_codes_sstr_inc = custom_target('extra_codes_sstr_inc',
    output: 'extra_codes_sstr.inc',
    input: [
        'src/utils/sstr.c',
        'src/utils/sstr.h',
    ],
    command: [
        'sh', '-c',
        'cd "@0@/src/utils" && "@1@" -i sstr.c > "@2@/extra_codes_sstr.inc" && "@1@" -i sstr.h >> "@2@/extra_codes_sstr.inc"'.format(
            meson.project_source_root(), xxd.full_path(), gencode_inc_dir),
    ],
)

#==============================================================================
# Libraries
#==============================================================================

utils_sources = [
    'src/utils/sstr.c',
    'src/utils/diag.c',
    'src/utils/error_codes.c',
    'src/utils/hash.c',
    'src/utils/hash_map.c',
    'src/utils/io.c',
    'src/utils/json_context.c',
]
if host_machine.system() == 'windows'
    utils_sources += 'src/utils/getopt_compat.c'
endif

utils_lib = static_library('utils',
    utils_sources,
    include_directories: 'src',
    dependencies: thread_dep,
)

struct_lib = static_library('struct',
    [
        'src/struct/struct_parse.c',
        'src/compat/compat_check.c',
    ],
    include_directories: 'src',
    link_with: utils_lib,
)

gencode_lib = static_library('gencode',
    [
        'src/gencode/gencode.c',
        'src/gencode/gencode_msgpack.c',
        'src/gencode/gencode_cbor.c',
        'src/gencode/gencode_cpp.c',
        'src/gencode/gencode_rust.c',
        'src/gencode/gencode_go.c',
        extra_codes_inc,
        extra_codes_msgpack_inc,
        extra_codes_cbor_inc,
    ],
    include_directories: 'src',
    c_args: ['-I' + gencode_inc_dir],
    link_with: utils_lib,
)

lsp_lib = static_library('lsp',
    [
        'src/lsp/lsp_jsonrpc.c',
        'src/lsp/lsp_server.c',
    ],
    include_directories: 'src',
    link_with: [struct_lib, utils_lib],
)

#==============================================================================
# Main executable
#==============================================================================

json_gen_c = executable('json-gen-c',
    [
        'src/main/main.c',
        extra_codes_sstr_inc,
    ],
    include_directories: 'src',
    link_with: [gencode_lib, struct_lib, lsp_lib, utils_lib],
    c_args: ['-I' + gencode_inc_dir],
    install: true,
)

install_man('doc/json-gen-c.1')

# pkg-config file
pkgconfig = import('pkgconfig')
pkgconfig.generate(
    name: 'json-gen-c',
    description: 'Schema-first JSON, MessagePack, and CBOR code generator for C, C++, Rust, and Go',
    version: meson.project_version(),
    variables: [
        'bindir=${prefix}/' + get_option('bindir'),
        'generator=${bindir}/json-gen-c',
    ],
)

#==============================================================================
# Tests
#==============================================================================

test('version', json_gen_c, args: ['--version'])
test('validate', json_gen_c,
    args: ['--validate-only', '-in', meson.project_source_root() / 'test/test.json-gen-c'],
)

python3 = find_program('python3', required: false)
if python3.found()
    test('lsp', python3,
        args: [meson.project_source_root() / 'test/lsp_test.py'],
        env: {'JSON_GEN_C_LSP_TEST_SERVER': json_gen_c.full_path()},
    )
endif
