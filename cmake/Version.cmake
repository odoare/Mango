# ──────────────────────────────────────────────────────────────────────────
# Version.cmake — the version comes from the git tag, nowhere else.
#
# Included before project(). Sets:
#   MANGO_VERSION_NUMBER   X.Y.Z, for project() and so for the hosts (VST3,
#                        AU, CLAP and the standalone need a plain number)
#   MANGO_VERSION_DISPLAY  what the window shows: "0.1.0" on the tag v0.1.0,
#                        "0.1.0-3-gabc1234" three commits after it,
#                        "0.0.0-dev" before any tag (or without git)
#
# The tag is the latest vX.Y.Z reachable from HEAD (git describe), the same
# pattern that triggers release.yml. -DMANGO_VERSION=X.Y.Z overrides it (both
# values then). CMake reconfigures by itself on a commit, a checkout or a new
# tag, so a local build never shows a stale version.
# ──────────────────────────────────────────────────────────────────────────

include_guard(GLOBAL)

set(MANGO_VERSION "" CACHE STRING "Override the version (X.Y.Z); empty: from the git tag")

if(MANGO_VERSION)
    if(NOT MANGO_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "MANGO_VERSION must be X.Y.Z, got '${MANGO_VERSION}'")
    endif()
    set(_mango_version "${MANGO_VERSION}")
    set(_mango_display "${MANGO_VERSION}")
else()
    set(_mango_version "0.0.0")
    set(_mango_display "0.0.0-dev")
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --match "v[0-9]*.[0-9]*.[0-9]*"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _mango_describe
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _mango_git_result)
        # v0.1.0, or v0.1.0-3-gabc1234 after it.
        if(_mango_git_result EQUAL 0 AND _mango_describe MATCHES "^v([0-9]+\\.[0-9]+\\.[0-9]+)(-.*)?$")
            set(_mango_version "${CMAKE_MATCH_1}")
            string(SUBSTRING "${_mango_describe}" 1 -1 _mango_display)
        endif()

        # Reconfigure when HEAD moves (a commit, a checkout) or a tag appears.
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --absolute-git-dir
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _mango_git_dir
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _mango_git_dir_result)
        if(_mango_git_dir_result EQUAL 0)
            set(_mango_watch "${_mango_git_dir}/HEAD" "${_mango_git_dir}/packed-refs" "${_mango_git_dir}/refs/tags")
            file(READ "${_mango_git_dir}/HEAD" _mango_head)
            if(_mango_head MATCHES "^ref: ([^\n]+)")
                list(APPEND _mango_watch "${_mango_git_dir}/${CMAKE_MATCH_1}")
            endif()
            foreach(_f IN LISTS _mango_watch)
                if(EXISTS "${_f}")
                    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_f}")
                endif()
            endforeach()
        endif()
    endif()
endif()

set(MANGO_VERSION_NUMBER "${_mango_version}")
set(MANGO_VERSION_DISPLAY "${_mango_display}")
message(STATUS "Mango version ${MANGO_VERSION_DISPLAY} (hosts see ${MANGO_VERSION_NUMBER})")
