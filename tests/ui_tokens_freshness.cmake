# JT4 -- docs/roadmap/JETONS-2026-11.md. src/ui/UiTokens.h is generated from
# design/tokens.json and committed: this test runs the generator in its check
# mode, which writes nothing and fails unless the committed header is, byte
# for byte, the one the committed file gives. Then it makes sure that check
# can fail: a tokens.json with one value changed, and a header touched by
# hand, are both refused, for that reason and no other. Last, the site's
# stylesheet the same script writes (JT5) has what it should, and its check
# refuses one touched by hand.
#
#   cmake -DSOURCE_DIR=<checkout> -DWORK_DIR=<scratch directory>
#         -P ui_tokens_freshness.cmake

cmake_minimum_required(VERSION 3.24)

foreach(_required IN ITEMS SOURCE_DIR WORK_DIR)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "ui_tokens_freshness.cmake needs -D${_required}=...")
    endif()
endforeach()

set(_generator "${SOURCE_DIR}/cmake/UiTokens.cmake")
set(_tokens "${SOURCE_DIR}/design/tokens.json")
set(_header "${SOURCE_DIR}/src/ui/UiTokens.h")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(_failures 0)
# The generator's refusal, as CMake prints it: it wraps a long message, so
# the words may stand on two lines.
set(_refusal "does[ \t\r\n]+not[ \t\r\n]+match")

# Runs the check of `header` against `tokens`; CHECK_STATUS and CHECK_TEXT
# come back.
function(run_check tokens header)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -DCHECK=ON "-DTOKENS=${tokens}"
                "-DHEADER=${header}" "-DFRESH=${WORK_DIR}/UiTokens.fresh.h"
                -P "${_generator}"
        RESULT_VARIABLE _status
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _error)
    set(CHECK_STATUS "${_status}" PARENT_SCOPE)
    set(CHECK_TEXT "${_output}${_error}" PARENT_SCOPE)
endfunction()

# fail(<text>...) -- the pieces of the text, one failure.
function(fail)
    string(CONCAT _text ${ARGV})
    message(SEND_ERROR "FAIL: ${_text}")
    math(EXPR _count "${_failures} + 1")
    set(_failures "${_count}" PARENT_SCOPE)
endfunction()

# 1. The committed header is the one the committed file gives.
run_check("${_tokens}" "${_header}")
if(CHECK_STATUS EQUAL 0)
    message(STATUS "PASS: src/ui/UiTokens.h is what design/tokens.json gives")
else()
    fail("src/ui/UiTokens.h is not what design/tokens.json gives:\n"
         "${CHECK_TEXT}")
endif()

# 2. One value of the file changed: the first colour that is a code rather
# than an alias, in the first theme, its last digit turned. Found by reading
# the file, so that the test outlives any change of the design system.
file(READ "${_tokens}" _json)
string(JSON _theme GET "${_json}" color themes 0 id)
string(JSON _count LENGTH "${_json}" color tokens)
math(EXPR _last "${_count} - 1")
set(_changed "")
foreach(_index RANGE ${_last})
    string(JSON _value GET "${_json}" color tokens ${_index} value ${_theme})
    if(_value MATCHES "^#[0-9A-Fa-f]+$")
        string(JSON _name GET "${_json}" color tokens ${_index} name)
        string(LENGTH "${_value}" _length)
        math(EXPR _end "${_length} - 1")
        string(SUBSTRING "${_value}" 0 ${_end} _head)
        string(SUBSTRING "${_value}" ${_end} 1 _digit)
        if(_digit STREQUAL "0")
            set(_turned "${_head}1")
        else()
            set(_turned "${_head}0")
        endif()
        string(JSON _mutated SET "${_json}" color tokens ${_index} value
               ${_theme} "\"${_turned}\"")
        file(WRITE "${WORK_DIR}/tokens.changed.json" "${_mutated}")
        set(_changed "${_name} (${_theme}) ${_value} -> ${_turned}")
        break()
    endif()
endforeach()
if(_changed STREQUAL "")
    fail("design/tokens.json has no colour code to change")
else()
    run_check("${WORK_DIR}/tokens.changed.json" "${_header}")
    if(CHECK_STATUS EQUAL 0)
        fail("a tokens.json with ${_changed} passes the check")
    elseif(NOT CHECK_TEXT MATCHES "${_refusal}")
        fail("a tokens.json with ${_changed} is refused for another reason:\n"
             "${CHECK_TEXT}")
    elseif(NOT EXISTS "${WORK_DIR}/UiTokens.fresh.h")
        fail("the refused check does not write the header it gives")
    else()
        message(STATUS "PASS: a tokens.json with ${_changed} is refused")
    endif()
endif()

# 3. The header touched by hand: one line added at its end.
file(READ "${_header}" _text)
file(WRITE "${WORK_DIR}/UiTokens.edited.h" "${_text}// edited by hand\n")
run_check("${_tokens}" "${WORK_DIR}/UiTokens.edited.h")
if(CHECK_STATUS EQUAL 0)
    fail("a header edited by hand passes the check")
elseif(NOT CHECK_TEXT MATCHES "${_refusal}")
    fail("a header edited by hand is refused for another reason:\n"
         "${CHECK_TEXT}")
else()
    message(STATUS "PASS: a header edited by hand is refused")
endif()

# 4. JT5 -- the site's stylesheet from the same file: a custom property per
# colour token in each theme block, an alias as var() of the property it
# names, a property per other token, an @font-face per font file, and no
# class. Its check mode compares it too.
set(_css "${WORK_DIR}/tokens.css")
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DTOKENS=${_tokens}"
            "-DHEADER=${WORK_DIR}/UiTokens.css-run.h" "-DCSS=${_css}"
            -P "${_generator}"
    RESULT_VARIABLE _status OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
if(NOT _status EQUAL 0 OR NOT EXISTS "${_css}")
    fail("the stylesheet is not written:\n${_output}${_error}")
else()
    file(READ "${_css}" _sheet)
    string(JSON _theme_count LENGTH "${_json}" color themes)
    string(JSON _color_count LENGTH "${_json}" color tokens)
    string(JSON _font_count LENGTH "${_json}" type fonts)
    # Counted by their names: a match holding its ";" would split in two as
    # a CMake list.
    string(REGEX MATCHALL "\n  --[a-z0-9-]+: " _properties "${_sheet}")
    list(LENGTH _properties _property_count)
    string(REGEX MATCHALL "@font-face \\{" _faces "${_sheet}")
    list(LENGTH _faces _face_count)
    string(REGEX MATCHALL "data-theme=" _blocks "${_sheet}")
    list(LENGTH _blocks _block_count)
    math(EXPR _colour_properties "${_theme_count} * ${_color_count}")
    if(_property_count LESS _colour_properties)
        fail("the stylesheet has ${_property_count} custom properties for "
             "${_colour_properties} colours in all themes")
    elseif(NOT _block_count EQUAL _theme_count)
        fail("the stylesheet has ${_block_count} theme blocks for "
             "${_theme_count} themes")
    elseif(NOT _face_count EQUAL _font_count)
        fail("the stylesheet has ${_face_count} @font-face for ${_font_count} "
             "font files")
    elseif(_sheet MATCHES "\n\\.[a-z]")
        fail("the stylesheet declares a class")
    elseif(NOT _sheet MATCHES "var\\(--[a-z0-9-]+\\)")
        fail("no alias of the stylesheet is a var()")
    else()
        message(STATUS "PASS: the stylesheet has ${_property_count} custom "
                       "properties, ${_block_count} theme blocks, "
                       "${_face_count} @font-face and no class")
    endif()
    file(APPEND "${_css}" "/* edited by hand */\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -DCHECK=ON "-DTOKENS=${_tokens}"
                "-DHEADER=${_header}" "-DCSS=${_css}" -P "${_generator}"
        RESULT_VARIABLE _status OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
    if(_status EQUAL 0)
        fail("a stylesheet edited by hand passes the check")
    else()
        message(STATUS "PASS: a stylesheet edited by hand is refused")
    endif()
endif()

if(NOT _failures EQUAL 0)
    message(FATAL_ERROR "${_failures} check(s) failed")
endif()
