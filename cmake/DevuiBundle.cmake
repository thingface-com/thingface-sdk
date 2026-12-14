# devui_add_bundle(<target> <web dir> [--product NAME] [--version V])  (T5.1)
# devui_add_bundle(<web dir> [...])  in an ESP-IDF component's CMakeLists (scope §6.3): the target is the component's
# Packs <web dir> into a DVU1 container at build time and links the generated C arrays (devui_bundle,
# devui_manifest) into <target>. The pack runs again whenever a file of the folder or the packer changes.
# On a library (an ESP-IDF component), the arrays are also forced into the link: the port picks them up by itself when
# the app passes no bundle (the hello world of scope §6.3 names none), and a weak reference alone pulls nothing from an
# archive.
# The signature (F3 T4.2, spec §13c.4): with the CMake variable DEVUI_SIGN_KEY (the maker's Ed25519 key, a PKCS#8 PEM
# of `devui keygen`; `idf.py -DDEVUI_SIGN_KEY=<file> build`) or --sign-key <file> in the options, the packer signs the
# bundle and the generated C has devui_bundle_sig too, which the port sends in the HELLO. The key file is an input: a
# new key signs again.
# The named actions (F3 B18 etapa 3): acoes.json beside <web dir> (main/acoes.json for main/web), or --acoes <file> in
# the options, goes in the manifest; the packer refuses a bad list and the build stops. The file is an input too, and
# creating or deleting it beside the folder packs again.

set(DEVUI_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "thingface-sdk root")

function(devui_add_bundle first)
    if(ARGC EQUAL 1 OR (ARGC GREATER 1 AND "${ARGV1}" MATCHES "^--"))
        if(NOT DEFINED COMPONENT_LIB)
            message(FATAL_ERROR "devui_add_bundle(<web dir>) is for an ESP-IDF component; elsewhere, name the target")
        endif()
        set(target "${COMPONENT_LIB}")
        set(web_dir "${first}")
        set(opts ${ARGN})
    else()
        set(target "${first}")
        set(opts ${ARGN})
        list(POP_FRONT opts web_dir)
    endif()
    # in an ESP-IDF build, the chip: the packer's size warning uses its room in the default table (decision of 15/10,
    # DP29 of the F2); elsewhere, the smallest room among the chips where the example fits (the packer's fallback)
    if(NOT "--target" IN_LIST opts)
        if(COMMAND idf_build_get_property)
            idf_build_get_property(chip IDF_TARGET)
        else()
            set(chip "${IDF_TARGET}")
        endif()
        if(chip)
            list(APPEND opts --target "${chip}")
        endif()
    endif()
    if(DEVUI_SIGN_KEY AND NOT "--sign-key" IN_LIST opts)
        get_filename_component(sign_key "${DEVUI_SIGN_KEY}" ABSOLUTE)
        list(APPEND opts --sign-key "${sign_key}")
    endif()
    set(key_dep "")
    list(FIND opts "--sign-key" at)
    if(at GREATER -1)
        math(EXPR at "${at} + 1")
        list(GET opts ${at} key_dep)
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(web "${web_dir}" ABSOLUTE)
    list(FIND opts "--acoes" at)
    if(at GREATER -1)
        math(EXPR at "${at} + 1")
        list(GET opts ${at} acoes_dep)
        get_filename_component(acoes_dep "${acoes_dep}" ABSOLUTE)  # the pack runs in the binary dir
        list(REMOVE_AT opts ${at})
        list(INSERT opts ${at} "${acoes_dep}")
    else()
        # the packer's default, acoes.json beside the folder; the glob is checked again at each build (a new file)
        get_filename_component(web_parent "${web}" DIRECTORY)
        file(GLOB acoes_dep CONFIGURE_DEPENDS "${web_parent}/acoes.json")
    endif()
    set(out "${CMAKE_CURRENT_BINARY_DIR}/devui_bundle_${target}")
    file(GLOB_RECURSE web_files CONFIGURE_DEPENDS "${web}/*")
    # the list itself is an input: a file deleted or renamed keeps old mtimes and must repack too (acoes.json as well)
    file(CONFIGURE OUTPUT "${out}/web_files.txt" CONTENT "${web_files};acoes=${acoes_dep}")
    add_custom_command(
        OUTPUT "${out}/devui_bundle.c" "${out}/bundle.dvu" "${out}/bundle.manifest.json"
        COMMAND "${Python3_EXECUTABLE}" "${DEVUI_SDK_DIR}/tools/devui_pack.py" "${web}" "${out}"
                --c-source "${out}/devui_bundle.c" ${opts}
        DEPENDS ${web_files} "${out}/web_files.txt" "${DEVUI_SDK_DIR}/tools/devui_pack.py"
                "${DEVUI_SDK_DIR}/tools/devui_sign.py" ${key_dep} ${acoes_dep}
        COMMENT "devui pack ${web_dir}"
        VERBATIM)
    target_sources(${target} PRIVATE "${out}/devui_bundle.c")
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "STATIC_LIBRARY" AND NOT MSVC)
        target_link_libraries(${target} INTERFACE "-Wl,-u,devui_bundle" "-Wl,-u,devui_manifest")
    endif()
endfunction()
