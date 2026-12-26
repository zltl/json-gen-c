# JsonGenCMacro.cmake
# Provides json_gen_c_generate() for downstream consumers.
#
# Usage:
#   find_package(JsonGenC REQUIRED)
#   add_executable(my_app main.c)
#   json_gen_c_generate(
#       TARGET my_app
#       SCHEMA "${CMAKE_CURRENT_SOURCE_DIR}/schema.json-gen-c"
#       OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated"
#       [FORMAT json|msgpack|cbor]
#       [CPP_WRAPPER]
#   )

function(json_gen_c_generate)
    cmake_parse_arguments(ARG "CPP_WRAPPER" "TARGET;SCHEMA;OUTPUT_DIR;FORMAT" "" ${ARGN})

    if(NOT ARG_TARGET)
        message(FATAL_ERROR "json_gen_c_generate: TARGET is required")
    endif()
    if(NOT ARG_SCHEMA)
        message(FATAL_ERROR "json_gen_c_generate: SCHEMA is required")
    endif()
    if(NOT ARG_OUTPUT_DIR)
        set(ARG_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    if(NOT ARG_FORMAT)
        set(ARG_FORMAT "json")
    endif()

    file(MAKE_DIRECTORY "${ARG_OUTPUT_DIR}")

    set(_cmd_args)
    if(ARG_FORMAT STREQUAL "msgpack")
        set(_gen_h "${ARG_OUTPUT_DIR}/msgpack.gen.h")
        set(_gen_c "${ARG_OUTPUT_DIR}/msgpack.gen.c")
        list(APPEND _cmd_args --format msgpack)
    elseif(ARG_FORMAT STREQUAL "cbor")
        set(_gen_h "${ARG_OUTPUT_DIR}/cbor.gen.h")
        set(_gen_c "${ARG_OUTPUT_DIR}/cbor.gen.c")
        list(APPEND _cmd_args --format cbor)
    elseif(ARG_FORMAT STREQUAL "json")
        set(_gen_h "${ARG_OUTPUT_DIR}/json.gen.h")
        set(_gen_c "${ARG_OUTPUT_DIR}/json.gen.c")
    else()
        message(FATAL_ERROR "json_gen_c_generate: unsupported FORMAT '${ARG_FORMAT}' (expected json, msgpack, or cbor)")
    endif()

    set(_sstr_h "${ARG_OUTPUT_DIR}/sstr.h")
    set(_sstr_c "${ARG_OUTPUT_DIR}/sstr.c")
    set(_outputs "${_gen_h}" "${_gen_c}" "${_sstr_h}" "${_sstr_c}")

    if(ARG_CPP_WRAPPER)
        list(APPEND _cmd_args --cpp-wrapper)
        list(APPEND _outputs "${ARG_OUTPUT_DIR}/json_gen_c.gen.hpp")
    endif()

    add_custom_command(
        OUTPUT ${_outputs}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}"
        COMMAND JsonGenC::json-gen-c ${_cmd_args} -in "${ARG_SCHEMA}" -out "${ARG_OUTPUT_DIR}"
        DEPENDS "${ARG_SCHEMA}" JsonGenC::json-gen-c
        COMMENT "Generating ${ARG_FORMAT} code from ${ARG_SCHEMA}"
        VERBATIM
    )

    target_sources(${ARG_TARGET} PRIVATE ${_outputs})
    target_include_directories(${ARG_TARGET} PRIVATE "${ARG_OUTPUT_DIR}")
endfunction()
