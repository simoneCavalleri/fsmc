# ==============================================================================
# FsmcTools.cmake - CMake helper module for fsmc code generator (v0.16+)
# ==============================================================================
#
# Provides the function:
#   fsmc_target_sources(<target>
#       DIAGRAMS <model1> [<model2>...]
#       [NAME <class_name>]
#       [NAMESPACE <namespace>]
#       [TARGET <cpp|c99>]
#       [LAYOUT <single|split>]
#       [RUNTIME <bundled|external>]
#       [RUNTIME_HEADER <hdr>]
#       [OUTPUT_DIR <dir>]
#       [OUTPUT_STEM <stem>]
#       [FORMAT <fmt>]
#       [STATE_DEF <name>]
#       [IMPORT_DIRS <dir1> ...]
#       [C_ABI] [MANIFEST] [NO_THREAD_SAFE] [FREESTANDING] [NO_STUBS] [ALLOW_DIAGRAM]
#   )
#
# Also accepts legacy keywords (STANDALONE, MODULAR, EMIT_C_ABI, EMIT_MANIFEST,
# ALLOW_DIAGRAM_CODEGEN, TARGET_LANG) mapped cleanly to the v0.16 CLI.
# ==============================================================================

function(fsmc_target_sources TARGET_NAME)
    set(options STANDALONE MODULAR NO_THREAD_SAFE NO_STUBS ALLOW_DIAGRAM ALLOW_DIAGRAM_CODEGEN FREESTANDING C_ABI EMIT_C_ABI MANIFEST EMIT_MANIFEST)
    set(oneValueArgs NAME NAMESPACE OUTPUT_DIR OUTPUT_STEM FORMAT TARGET TARGET_LANG LAYOUT RUNTIME RUNTIME_HEADER STATE_DEF)
    set(multiValueArgs DIAGRAMS IMPORT_DIRS)

    cmake_parse_arguments(FSM_ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(FSM_ARG_TARGET AND NOT FSM_ARG_TARGET_LANG)
        set(FSM_ARG_TARGET_LANG "${FSM_ARG_TARGET}")
    endif()

    if(NOT FSM_ARG_DIAGRAMS)
        message(FATAL_ERROR "fsmc_target_sources: No DIAGRAMS specified for target ${TARGET_NAME}")
    endif()

    if(NOT FSM_ARG_OUTPUT_DIR)
        set(FSM_ARG_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_${TARGET_NAME}")
    endif()

    file(MAKE_DIRECTORY "${FSM_ARG_OUTPUT_DIR}")

    if(DEFINED FSMC_HOST_EXECUTABLE AND NOT "${FSMC_HOST_EXECUTABLE}" STREQUAL "")
        set(FSMC_EXE "${FSMC_HOST_EXECUTABLE}")
        set(FSMC_DEP "${FSMC_HOST_EXECUTABLE}")
    elseif(TARGET fsmc)
        set(FSMC_EXE "$<TARGET_FILE:fsmc>")
        set(FSMC_DEP fsmc)
    elseif(TARGET fsmc::fsmc)
        set(FSMC_EXE "$<TARGET_FILE:fsmc::fsmc>")
        set(FSMC_DEP fsmc::fsmc)
    else()
        find_program(FSMC_EXE NAMES fsmc REQUIRED)
        set(FSMC_DEP "${FSMC_EXE}")
    endif()

    set(GENERATED_HEADERS "")

    foreach(DIAGRAM_PATH IN LISTS FSM_ARG_DIAGRAMS)
        get_filename_component(DIAGRAM_NAME "${DIAGRAM_PATH}" NAME_WE)
        get_filename_component(DIAGRAM_ABS "${DIAGRAM_PATH}" ABSOLUTE)
        if(FSM_ARG_OUTPUT_STEM)
            set(DIAGRAM_NAME "${FSM_ARG_OUTPUT_STEM}")
        endif()

        set(IS_C99_TARGET FALSE)
        if(FSM_ARG_TARGET_LANG STREQUAL "c99" OR FSM_ARG_TARGET_LANG STREQUAL "c")
            set(IS_C99_TARGET TRUE)
        endif()

        set(USE_SINGLE_LAYOUT FALSE)
        if(FSM_ARG_LAYOUT STREQUAL "single" OR FSM_ARG_STANDALONE)
            set(USE_SINGLE_LAYOUT TRUE)
        endif()

        set(USE_EXTERNAL_RUNTIME FALSE)
        if(FSM_ARG_RUNTIME STREQUAL "external" OR FSM_ARG_MODULAR OR FSM_ARG_RUNTIME_HEADER)
            set(USE_EXTERNAL_RUNTIME TRUE)
        endif()

        set(WANT_C_ABI FALSE)
        if(FSM_ARG_C_ABI OR FSM_ARG_EMIT_C_ABI)
            set(WANT_C_ABI TRUE)
        endif()

        set(WANT_MANIFEST FALSE)
        if(FSM_ARG_MANIFEST OR FSM_ARG_EMIT_MANIFEST)
            set(WANT_MANIFEST TRUE)
        endif()

        set(DEPFILE_PATH "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}.d")

        if(IS_C99_TARGET)
            set(OUTPUT_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}.h")
            set(OUTPUT_C_SOURCE "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}.c")
            set(CLI_ARGS -i "${DIAGRAM_ABS}" -d "${FSM_ARG_OUTPUT_DIR}" --stem "${DIAGRAM_NAME}" -t c99 --depfile "${DEPFILE_PATH}")
            set(CMD_OUTPUTS "${OUTPUT_HEADER}" "${OUTPUT_C_SOURCE}")
        elseif(USE_SINGLE_LAYOUT AND NOT WANT_C_ABI)
            set(OUTPUT_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}_fsm.hpp")
            set(CLI_ARGS -i "${DIAGRAM_ABS}" -o "${OUTPUT_HEADER}" --layout single --depfile "${DEPFILE_PATH}")
            set(CMD_OUTPUTS "${OUTPUT_HEADER}")
        else()
            set(OUTPUT_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}_fsm.hpp")
            set(CLI_ARGS -i "${DIAGRAM_ABS}" -d "${FSM_ARG_OUTPUT_DIR}" --stem "${DIAGRAM_NAME}" --depfile "${DEPFILE_PATH}")
            if(USE_SINGLE_LAYOUT)
                list(APPEND CLI_ARGS --layout single)
                set(OUTPUT_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}.hpp")
                set(CMD_OUTPUTS "${OUTPUT_HEADER}")
            else()
                list(APPEND CLI_ARGS --layout split)
                set(OUTPUT_PORTS_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}_ports.hpp")
                set(CMD_OUTPUTS "${OUTPUT_HEADER}" "${OUTPUT_PORTS_HEADER}")
            endif()
        endif()

        if(FSM_ARG_ALLOW_DIAGRAM OR FSM_ARG_ALLOW_DIAGRAM_CODEGEN)
            list(APPEND CLI_ARGS --allow-diagram)
        endif()

        if(FSM_ARG_NAME)
            list(APPEND CLI_ARGS --name "${FSM_ARG_NAME}")
        endif()

        if(FSM_ARG_NAMESPACE)
            list(APPEND CLI_ARGS --namespace "${FSM_ARG_NAMESPACE}")
        endif()

        if(FSM_ARG_FORMAT)
            list(APPEND CLI_ARGS --format "${FSM_ARG_FORMAT}")
        endif()

        if(FSM_ARG_STATE_DEF)
            list(APPEND CLI_ARGS --state-def "${FSM_ARG_STATE_DEF}")
        endif()

        foreach(IMP_DIR IN LISTS FSM_ARG_IMPORT_DIRS)
            get_filename_component(IMP_ABS "${IMP_DIR}" ABSOLUTE)
            list(APPEND CLI_ARGS -I "${IMP_ABS}")
        endforeach()

        if(NOT IS_C99_TARGET)
            if(USE_EXTERNAL_RUNTIME)
                list(APPEND CLI_ARGS --runtime external)
                if(FSM_ARG_RUNTIME_HEADER)
                    list(APPEND CLI_ARGS --runtime-header "${FSM_ARG_RUNTIME_HEADER}")
                endif()
            else()
                list(APPEND CLI_ARGS --runtime bundled)
            endif()

            if(FSM_ARG_NO_THREAD_SAFE)
                list(APPEND CLI_ARGS --no-thread-safe)
            endif()

            if(FSM_ARG_FREESTANDING)
                list(APPEND CLI_ARGS --freestanding)
            endif()

            if(FSM_ARG_NO_STUBS)
                list(APPEND CLI_ARGS --no-stubs)
            endif()

            if(WANT_C_ABI)
                list(APPEND CLI_ARGS --c-abi)
                set(OUTPUT_C_HEADER "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}_c.h")
                set(OUTPUT_C_SOURCE "${FSM_ARG_OUTPUT_DIR}/${DIAGRAM_NAME}_c.cpp")
                list(APPEND CMD_OUTPUTS "${OUTPUT_C_HEADER}" "${OUTPUT_C_SOURCE}")
            endif()
        endif()

        if(WANT_MANIFEST)
            list(APPEND CLI_ARGS --manifest)
        endif()

        if(IS_C99_TARGET)
            set(GEN_COMMENT "Generating Pure-C99 FSM artifacts from ${DIAGRAM_ABS}")
        else()
            set(GEN_COMMENT "Generating C++17 FSM artifacts from ${DIAGRAM_ABS}")
        endif()

        if(CMAKE_GENERATOR MATCHES "Ninja|Unix Makefiles")
            add_custom_command(
                OUTPUT ${CMD_OUTPUTS}
                COMMAND ${FSMC_EXE} ${CLI_ARGS}
                DEPENDS "${DIAGRAM_ABS}" ${FSMC_DEP}
                DEPFILE "${DEPFILE_PATH}"
                COMMENT "${GEN_COMMENT}"
                VERBATIM
            )
        else()
            add_custom_command(
                OUTPUT ${CMD_OUTPUTS}
                COMMAND ${FSMC_EXE} ${CLI_ARGS}
                DEPENDS "${DIAGRAM_ABS}" ${FSMC_DEP}
                COMMENT "${GEN_COMMENT}"
                VERBATIM
            )
        endif()
        list(APPEND GENERATED_HEADERS ${CMD_OUTPUTS})
    endforeach()

    target_sources(${TARGET_NAME} PRIVATE ${GENERATED_HEADERS})
    target_include_directories(${TARGET_NAME} PRIVATE "${FSM_ARG_OUTPUT_DIR}")
endfunction()
