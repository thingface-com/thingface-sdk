# The clock floor's start (scope §6.5, F1 T2.12): the build date, in seconds since 1970. A date in the future would
# give every device of the build a floor ahead of every legitimate certificate, refused until an OTA; so the date
# never comes from a clock that may run ahead when there is a better one (decision of 15/10, adjusted the same day):
# - with no SOURCE_DATE_EPOCH, the date of the SDK's newest commit: reproducible, and never in the future of the code;
# - with SOURCE_DATE_EPOCH, that date, refused when it is more than a day after the SDK's newest commit;
# - with no commit date (the package of the Registry, a copy outside git), SOURCE_DATE_EPOCH or the PC's clock, with
#   a line in the configure output.
# Every date before 2024 is refused: CMake turns a SOURCE_DATE_EPOCH it cannot represent into "", 0 or a negative
# number, silently, and a floor that old would never rise again (397 days at most per leaf, Q24).
#
#   devui_build_epoch(<out var> <SDK dir>)
#   cmake -DDEVUI_SDK_DIR=<SDK dir> -P DevuiBuildEpoch.cmake      (the tests: prints DEVUI_BUILD_EPOCH=<s>)

set(DEVUI_BUILD_EPOCH_SLACK_S 86400) # a day: time zones and a build right after a commit made elsewhere

function(devui_build_epoch out sdk_dir)
    set(commit "")
    find_package(Git QUIET)
    if(GIT_FOUND)
        # the newest commit touching the SDK: in its own repository, HEAD; vendored in an app's, the last that changed it
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${sdk_dir}" log -1 --format=%ct -- .
                        RESULT_VARIABLE rc OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT rc EQUAL 0 OR NOT commit MATCHES "^[0-9]+$")
            set(commit "")
        endif()
    endif()
    set(explicit OFF)
    if(NOT "$ENV{SOURCE_DATE_EPOCH}" STREQUAL "")
        set(explicit ON)
    endif()

    if(NOT explicit AND NOT commit STREQUAL "")
        set(epoch "${commit}")
        set(source "the SDK's newest commit")
    else()
        string(TIMESTAMP epoch "%s" UTC) # SOURCE_DATE_EPOCH when set, else the PC's clock
        if(explicit)
            set(source "SOURCE_DATE_EPOCH")
        else()
            set(source "the PC's clock")
            message(STATUS "devui: no commit date for the SDK in ${sdk_dir}: the build date ${epoch} (the clock "
                           "floor's start) comes from the PC's clock, unchecked; SOURCE_DATE_EPOCH sets it")
        endif()
    endif()

    if(NOT epoch MATCHES "^[0-9]+$" OR epoch LESS 1704067200)
        message(FATAL_ERROR "devui: the build date (the clock floor's start) is unreadable or before 2024: "
                            "\"${epoch}\", from ${source} (SOURCE_DATE_EPOCH=\"$ENV{SOURCE_DATE_EPOCH}\"); it must be "
                            "the build's date in seconds since 1970")
    endif()
    if(explicit AND NOT commit STREQUAL "")
        math(EXPR ahead "${epoch} - ${commit}")
        if(ahead GREATER DEVUI_BUILD_EPOCH_SLACK_S)
            math(EXPR days "${ahead} / 86400")
            message(FATAL_ERROR
                "devui: SOURCE_DATE_EPOCH=${epoch} is ${ahead} s (${days} days) after the SDK's newest commit "
                "(${commit}), more than a day. The build date becomes the clock floor of every device of this build "
                "(scope §6.5): a date in the future makes them refuse every legitimate certificate. Unset "
                "SOURCE_DATE_EPOCH to take the commit's date, or give a date at most a day after it.")
        endif()
    endif()
    set(${out} "${epoch}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    devui_build_epoch(epoch "${DEVUI_SDK_DIR}")
    message("DEVUI_BUILD_EPOCH=${epoch}")
endif()
