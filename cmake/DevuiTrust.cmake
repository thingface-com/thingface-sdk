# The trust profile of the ESP-IDF component (F1 T2.10, T2.11; scope §6.5, §10.4, §10.5): the roots and the order keys
# the firmware carries, by the Kconfig choice DEVUI_TRUST, checked by tools/devui_trust.py when the build is configured
# (a refusal stops the configure, so the release build with a test root, or without an order key, does not compile)
# and found again by hash in the app image after the link.
#
#   devui_trust(<component lib> <SDK dir> <component dir>)
#
# release   the folder of CONFIG_DEVUI_RELEASE_TRUST_DIR (empty: <component>/trust/release), pinned by
#           <component>/trust/production.sha256, filled by the ceremony of 19/11/2026 (TM.8)
# dev       <component>/trust/staging/roots.pem, plus CONFIG_DEVUI_DEV_TEST_ROOTS (optional)
# endpoint  CONFIG_DEVUI_ENDPOINT_ROOTS (test or self-host)
# dev and endpoint take the order keys of CONFIG_DEVUI_ORDER_KEYS_DIR; empty, dev takes the SDK's staging ones
# (<component>/trust/staging/order-*.pub.pem, decision of 16/10) and endpoint none (the slot stays empty). The owner keys
# (F3 T4.6) come from the same folder: owner.pub.pem and owner-next.pub.pem; release requires owner.pub.pem (answer 24
# of 26/10: without it the configure fails), dev and endpoint may go without.
# Relative paths are relative to the project.

function(_devui_trust_path out value)
    idf_build_get_property(project_dir PROJECT_DIR)
    if(NOT "${value}" STREQUAL "" AND NOT IS_ABSOLUTE "${value}")
        set(value "${project_dir}/${value}")
    endif()
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

function(devui_trust lib sdk comp)
    idf_build_get_property(python PYTHON)
    set(trust "${comp}/trust")
    set(gen "${CMAKE_CURRENT_BINARY_DIR}/devui_trust")
    set(pins "${trust}/production.sha256")
    set(args --pins "${pins}" --nonprod "${trust}/nonproduction.sha256" --out "${gen}")
    set(inputs "${pins}" "${trust}/nonproduction.sha256" "${sdk}/tools/devui_trust.py")
    if(CONFIG_DEVUI_TRUST_RELEASE)
        set(profile release)
        _devui_trust_path(dir "${CONFIG_DEVUI_RELEASE_TRUST_DIR}")
        if("${dir}" STREQUAL "")
            set(dir "${trust}/release")
        endif()
        list(APPEND args --release-dir "${dir}")
        list(APPEND inputs "${dir}/roots.pem" "${dir}/order-active.pub.pem" "${dir}/order-backup.pub.pem"
             "${dir}/order-continuity.pub.pem" "${dir}/owner.pub.pem" "${dir}/owner-next.pub.pem")
    elseif(CONFIG_DEVUI_TRUST_DEV)
        set(profile dev)
        list(APPEND args --staging-roots "${trust}/staging/roots.pem")
        list(APPEND inputs "${trust}/staging/roots.pem")
        _devui_trust_path(test "${CONFIG_DEVUI_DEV_TEST_ROOTS}")
        if(NOT "${test}" STREQUAL "")
            list(APPEND args --test-roots "${test}")
            list(APPEND inputs "${test}")
        endif()
    elseif(CONFIG_DEVUI_ENDPOINT_TEST)
        set(profile endpoint)
        _devui_trust_path(roots "${CONFIG_DEVUI_ENDPOINT_ROOTS}")
        list(APPEND args --roots "${roots}")
        list(APPEND inputs "${roots}")
    else()
        message(FATAL_ERROR "devui: nenhum perfil de confiança (CONFIG_DEVUI_TRUST_RELEASE, _DEV ou "
                            "CONFIG_DEVUI_ENDPOINT_TEST): o Kconfig do componente não foi lido?")
    endif()
    if(NOT profile STREQUAL "release")
        _devui_trust_path(keys "${CONFIG_DEVUI_ORDER_KEYS_DIR}")
        if("${keys}" STREQUAL "" AND profile STREQUAL "dev")
            set(keys "${trust}/staging")
        endif()
        if(NOT "${keys}" STREQUAL "")
            list(APPEND args --order-keys "${keys}")
            list(APPEND inputs "${keys}/order-active.pub.pem" "${keys}/order-backup.pub.pem"
                 "${keys}/order-continuity.pub.pem" "${keys}/owner.pub.pem" "${keys}/owner-next.pub.pem")
        endif()
    endif()
    # a change in any input, a missing one created later included, configures again
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs})
    execute_process(COMMAND "${python}" "${sdk}/tools/devui_trust.py" configure --profile ${profile} ${args}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "devui: o perfil de confiança ${profile} recusou o build (F1 T2.10, T2.11):\n${err}${out}")
    endif()
    string(STRIP "${out}" out)
    message(STATUS "${out}")
    target_include_directories(${lib} PRIVATE "${gen}")
    target_compile_definitions(${lib} PRIVATE DEVUI_TRUST_GEN=1)
    # after the link, the image is checked too: at the end of the project's directory, where the app target exists
    set_property(GLOBAL PROPERTY DEVUI_TRUST_CHECK "${python};${sdk}/tools/devui_trust.py;${profile};${gen};${pins}")
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _devui_trust_check_bin)
endfunction()

function(_devui_trust_check_bin)
    get_property(c GLOBAL PROPERTY DEVUI_TRUST_CHECK)
    list(GET c 0 python)
    list(GET c 1 tool)
    list(GET c 2 profile)
    list(GET c 3 gen)
    list(GET c 4 pins)
    if(NOT TARGET app) # esp-idf-sys (Rust) links the ELF by itself: the configure check above still holds
        return()
    endif()
    idf_build_get_property(build_dir BUILD_DIR)
    idf_build_get_property(exe EXECUTABLE_NAME)
    # esp-idf-sys (Rust) has an app target too, but its libespidf.elf links nothing of the SDK (cargo links the
    # firmware's ELF by itself), so the image has no trust block to find: the configure check above still holds
    if(exe STREQUAL "libespidf")
        return()
    endif()
    add_custom_command(TARGET app POST_BUILD
                       COMMAND "${python}" "${tool}" check-bin --profile ${profile}
                               --expect "${gen}/devui_trust_expect.json" --pins "${pins}" "${build_dir}/${exe}.bin"
                       VERBATIM)
endfunction()
