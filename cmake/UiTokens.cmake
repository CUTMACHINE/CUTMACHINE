# JT2 -- docs/roadmap/JETONS-2026-11.md. Writes src/ui/UiTokens.h from the
# design system's tokens, design/tokens.json, so that a value of the design
# changes in one place: the design system, whose file replaces
# design/tokens.json whole.
#
#   cmake -P cmake/UiTokens.cmake
#   cmake -DTOKENS=<tokens.json> -DHEADER=<UiTokens.h> -P cmake/UiTokens.cmake
#   cmake -DCHECK=ON [-DFRESH=<path>] -P cmake/UiTokens.cmake
#   cmake -DCSS=<tokens.css> -P cmake/UiTokens.cmake
#
# CHECK (JT4) writes nothing: it fails unless HEADER is, byte for byte, the
# header TOKENS gives, and then writes that header to FRESH when one is given
# (tests/ui_tokens_freshness.cmake runs it in both builds).
#
# CSS (JT5) also writes the site's stylesheet from the same file:
# the colours as custom properties per theme (the first theme also under
# :root, so it is the default), an alias as var() of the property it names,
# the other tokens, the font families and the type styles as properties of
# :root (`--text-<style>: <weight> <size>/<line height> var(--font-<family>)`,
# as the design system's own export writes them), and an @font-face per font
# file, its url relative to the stylesheet. No class: a global class name
# could meet one of the site's. With CHECK, a CSS that exists is compared too.
#
# A script of CMake's, as EmbedProcedures.cmake and BuildInfo.cmake are: the
# build needs nothing more to run it, on the Mac as in the build without a
# window, and CMake reads JSON itself (string(JSON), 3.19). The header is
# committed rather than written at build time, so that a change of the design
# reads in review.
#
# What the header holds:
# - each colour token, once per theme, as a ui::theme::Color in the theme's
#   namespace (ui::tokens::clair::kPapier). A channel is its byte divided by
#   255 and rounded to three decimals, UiTheme.h's convention (kAccent is
#   #FF5A1F, {1.000, 0.353, 0.122}); three decimals always give the byte
#   back, and the rounding is done in integers, which CMake's math() is;
# - an alias ("{encre-de-fer}") as a reference to the constant it names, not
#   a copy, declared after it;
# - one Palette per theme, a member per colour token in the file's order,
#   and PaletteFor(Theme), so that a view picks a theme without a second copy
#   of its drawing code;
# - every other group of tokens (metriques, radius, spacing) as constexpr
#   double, in points, the groups in alphabetical order (CMake's reader sorts
#   an object's keys);
# - kColorTokens and kDimensionTokens, every token by its name in the file,
#   which tests/ui_tokens_tests.cc checks against the file;
# - each token's usage, quoted from the file, as its comment.
# The type styles stay out of it: nothing in the engine reads them yet
# (FO4, docs/roadmap/FORMES-2026-11.md).
#
# What it cannot translate it refuses, naming the token: an alias to an
# unknown token or in a cycle, a colour that is not #RRGGBB or #RRGGBBAA, a
# dimension that is not in px, a name outside [a-z0-9-], a theme missing
# from a token. The output is bracketed by clang-format off: its layout is
# the generator's, and the test compares it byte for byte (JT4).

cmake_minimum_required(VERSION 3.24)

get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT DEFINED TOKENS OR TOKENS STREQUAL "")
    set(TOKENS "${_root}/design/tokens.json")
endif()
if(NOT DEFINED HEADER OR HEADER STREQUAL "")
    set(HEADER "${_root}/src/ui/UiTokens.h")
endif()
if(NOT EXISTS "${TOKENS}")
    message(FATAL_ERROR "UiTokens.cmake: no tokens file at ${TOKENS}")
endif()
file(READ "${TOKENS}" _json)

# _tokens_fail(<text>...) -- the pieces of the text, one message.
function(_tokens_fail)
    string(CONCAT _text ${ARGV})
    message(FATAL_ERROR "UiTokens.cmake: ${_text} (${TOKENS})")
endfunction()

# _get(<out> <path>...) -- the value at the path, a failure naming it if
# there is none. A string comes back unquoted, an object or array as JSON.
function(_get out)
    string(JSON _value ERROR_VARIABLE _error GET "${_json}" ${ARGN})
    if(_error)
        string(REPLACE ";" " " _path "${ARGN}")
        _tokens_fail("nothing at ${_path}: ${_error}")
    endif()
    set(${out} "${_value}" PARENT_SCOPE)
endfunction()

# _length(<out> <path>...) -- the length of the array at the path.
function(_length out)
    string(JSON _type ERROR_VARIABLE _error TYPE "${_json}" ${ARGN})
    if(_error OR NOT _type STREQUAL "ARRAY")
        string(REPLACE ";" " " _path "${ARGN}")
        _tokens_fail("${_path} is not an array")
    endif()
    string(JSON _value LENGTH "${_json}" ${ARGN})
    set(${out} "${_value}" PARENT_SCOPE)
endfunction()

# _camel(<out> <name>) -- "papier-releve" as "PapierReleve".
function(_camel out name)
    string(REPLACE "-" ";" _parts "${name}")
    set(_result "")
    foreach(_part IN LISTS _parts)
        string(SUBSTRING "${_part}" 0 1 _first)
        string(SUBSTRING "${_part}" 1 -1 _rest)
        string(TOUPPER "${_first}" _first)
        string(APPEND _result "${_first}${_rest}")
    endforeach()
    set(${out} "${_result}" PARENT_SCOPE)
endfunction()

function(_check_name name what)
    if(NOT name MATCHES "^[a-z][a-z0-9]*(-[a-z0-9]+)*$")
        _tokens_fail("${what} \"${name}\" is not made of [a-z0-9-]")
    endif()
endfunction()

# _channel(<out> <two hex digits>) -- the byte over 255, to three decimals:
# round(byte * 1000 / 255) in integers. 2000 * byte is even and 255 odd, so
# no channel ever falls on a half to break.
function(_channel out pair)
    math(EXPR _byte "0x${pair}")
    math(EXPR _thousandths "(${_byte} * 2000 + 255) / 510")
    math(EXPR _whole "${_thousandths} / 1000")
    math(EXPR _fraction "${_thousandths} % 1000")
    if(_fraction LESS 10)
        set(_fraction "00${_fraction}")
    elseif(_fraction LESS 100)
        set(_fraction "0${_fraction}")
    endif()
    set(${out} "${_whole}.${_fraction}f" PARENT_SCOPE)
endfunction()

# _color(<out> <#RRGGBB or #RRGGBBAA> <token>) -- the Color initialiser.
function(_color out written token)
    string(TOUPPER "${written}" hex)
    if(NOT hex MATCHES "^#([0-9A-F][0-9A-F])([0-9A-F][0-9A-F])([0-9A-F][0-9A-F])([0-9A-F][0-9A-F])?$")
        _tokens_fail("colour ${token} is \"${written}\", neither #RRGGBB nor "
                     "#RRGGBBAA")
    endif()
    set(_alpha_pair "${CMAKE_MATCH_4}")
    _channel(_red "${CMAKE_MATCH_1}")
    _channel(_green "${CMAKE_MATCH_2}")
    _channel(_blue "${CMAKE_MATCH_3}")
    set(_alpha "1.0f")
    if(NOT _alpha_pair STREQUAL "")
        _channel(_alpha "${_alpha_pair}")
    endif()
    set(${out} "{${_red}, ${_green}, ${_blue}, ${_alpha}}" PARENT_SCOPE)
endfunction()

# _comment(<out> <indent> <text>) -- the text as // lines of at most 80
# bytes. While the words are a CMake list, the characters that list syntax
# reads (; [ ]) stand in for control characters that no text carries.
string(ASCII 29 _open_bracket)
string(ASCII 30 _close_bracket)
string(ASCII 31 _semicolon)
function(_comment out indent text)
    if(text MATCHES "\\\\")
        _tokens_fail("a usage holds a backslash, which would continue its "
                     "C++ comment onto the next line: ${text}")
    endif()
    string(REPLACE ";" "${_semicolon}" text "${text}")
    string(REPLACE "[" "${_open_bracket}" text "${text}")
    string(REPLACE "]" "${_close_bracket}" text "${text}")
    string(REGEX REPLACE "[\r\n\t]" " " text "${text}")
    string(REGEX MATCHALL "[^ ]+" _words "${text}")
    set(_lines "")
    set(_line "")
    foreach(_word IN LISTS _words)
        if(_line STREQUAL "")
            set(_line "${indent}// ${_word}")
            continue()
        endif()
        set(_candidate "${_line} ${_word}")
        string(LENGTH "${_candidate}" _size)
        if(_size GREATER 80)
            string(APPEND _lines "${_line}\n")
            set(_line "${indent}// ${_word}")
        else()
            set(_line "${_candidate}")
        endif()
    endforeach()
    if(NOT _line STREQUAL "")
        string(APPEND _lines "${_line}\n")
    endif()
    string(REPLACE "${_semicolon}" ";" _lines "${_lines}")
    string(REPLACE "${_open_bracket}" "[" _lines "${_lines}")
    string(REPLACE "${_close_bracket}" "]" _lines "${_lines}")
    set(${out} "${_lines}" PARENT_SCOPE)
endfunction()

# ---- Themes ----
_length(_theme_count color themes)
if(_theme_count EQUAL 0)
    _tokens_fail("color.themes is empty")
endif()
math(EXPR _last_theme "${_theme_count} - 1")
set(_themes "")
foreach(_index RANGE ${_last_theme})
    _get(_theme color themes ${_index} id)
    if(NOT _theme MATCHES "^[a-z][a-z0-9]*$")
        _tokens_fail("theme \"${_theme}\" is not made of [a-z0-9]")
    endif()
    if(_theme IN_LIST _themes)
        _tokens_fail("theme ${_theme} is declared twice")
    endif()
    list(APPEND _themes "${_theme}")
endforeach()

# ---- Colour tokens: their names, then each theme's value ----
_length(_color_count color tokens)
if(_color_count EQUAL 0)
    _tokens_fail("color.tokens is empty")
endif()
math(EXPR _last_color "${_color_count} - 1")
set(_colors "")
foreach(_index RANGE ${_last_color})
    _get(_name color tokens ${_index} name)
    _check_name("${_name}" "colour token")
    if(_name IN_LIST _colors)
        _tokens_fail("colour token ${_name} is declared twice")
    endif()
    list(APPEND _colors "${_name}")
    _get(_usage_${_name} color tokens ${_index} usage)
    string(JSON _members ERROR_VARIABLE _error LENGTH "${_json}"
           color tokens ${_index} value)
    if(_error)
        _tokens_fail("colour token ${_name} has no value object")
    endif()
    if(NOT _members EQUAL _theme_count)
        _tokens_fail("colour token ${_name} has ${_members} values for "
                     "${_theme_count} themes")
    endif()
    foreach(_theme IN LISTS _themes)
        string(JSON _value ERROR_VARIABLE _error GET "${_json}"
               color tokens ${_index} value ${_theme})
        if(_error)
            _tokens_fail("colour token ${_name} has no value for ${_theme}")
        endif()
        set(_value_${_theme}_${_name} "${_value}")
    endforeach()
endforeach()

# ---- Header ----
set(_out "")
string(APPEND _out
"// Generated from design/tokens.json by cmake/UiTokens.cmake -- do not edit.
// A value changes in the design system; its tokens.json then replaces
// design/tokens.json whole (design/README.md) and `cmake -P
// cmake/UiTokens.cmake` writes this file again.
//
// JT2 -- docs/roadmap/JETONS-2026-11.md. The design system's tokens as C++:
// each colour once per theme, an alias as a reference to the constant it
// names, one Palette per theme, the other tokens in points, and every token
// by its name for what checks them against the file
// (tests/ui_tokens_tests.cc). A token's comment is its usage, quoted from
// tokens.json, in the design system's French.
// clang-format off
#pragma once

#include \"UiColor.h\"

namespace ui::tokens {

using ui::theme::Color;

")

# Themes, in the file's order.
string(APPEND _out "// The themes of tokens.json, in its order.\nenum class Theme {")
set(_separator " ")
foreach(_theme IN LISTS _themes)
    _camel(_camel_theme "${_theme}")
    string(APPEND _out "${_separator}k${_camel_theme}")
    set(_separator ", ")
endforeach()
string(APPEND _out " };\ninline constexpr int kThemeCount = ${_theme_count};\n")
string(APPEND _out "inline constexpr const char* kThemeNames[kThemeCount] = {")
set(_separator "")
foreach(_theme IN LISTS _themes)
    string(APPEND _out "${_separator}\"${_theme}\"")
    set(_separator ", ")
endforeach()
string(APPEND _out "};\n")

# Every other group of tokens: an object holding a "tokens" array of
# {name, value in px, usage}. The groups come in alphabetical order: CMake's
# reader keeps an object's keys sorted, not as the file wrote them.
string(JSON _group_count LENGTH "${_json}")
math(EXPR _last_group "${_group_count} - 1")
set(_dimensions "")
foreach(_group_index RANGE ${_last_group})
    string(JSON _group MEMBER "${_json}" ${_group_index})
    if(_group MATCHES "^(name|version|color|type)$")
        continue()
    endif()
    _length(_count ${_group} tokens)
    if(_count EQUAL 0)
        continue()
    endif()
    string(APPEND _out "\n// ---- ${_group} (points) ----\n")
    math(EXPR _last "${_count} - 1")
    foreach(_index RANGE ${_last})
        _get(_name ${_group} tokens ${_index} name)
        _check_name("${_name}" "${_group} token")
        if(_name IN_LIST _dimensions)
            _tokens_fail("token ${_name} is declared twice")
        endif()
        list(APPEND _dimensions "${_name}")
        _get(_value ${_group} tokens ${_index} value)
        if(NOT _value MATCHES "^([0-9]+)(\\.[0-9]+)?px$")
            _tokens_fail("${_group} token ${_name} is \"${_value}\", not a "
                         "number of px")
        endif()
        set(_number "${CMAKE_MATCH_1}${CMAKE_MATCH_2}")
        if("${CMAKE_MATCH_2}" STREQUAL "")
            set(_number "${_number}.0")
        endif()
        _get(_usage ${_group} tokens ${_index} usage)
        _comment(_text "" "${_name} -- ${_usage}")
        _camel(_camel_name "${_name}")
        string(APPEND _out "${_text}inline constexpr double k${_camel_name} = ${_number};\n")
        set(_group_of_${_name} "${_group}")
        set(_constant_of_${_name} "k${_camel_name}")
        set(_px_of_${_name} "${_value}")
        set(_dimension_usage_${_name} "${_usage}")
    endforeach()
endforeach()

# Colours, a namespace per theme: the literal values in the file's order,
# then the aliases, each after the constant it names.
foreach(_theme IN LISTS _themes)
    string(APPEND _out "\nnamespace ${_theme} {\n\n")
    set(_pending "")
    foreach(_name IN LISTS _colors)
        set(_value "${_value_${_theme}_${_name}}")
        _camel(_camel_name "${_name}")
        if(_value MATCHES "^{(.*)}$")
            set(_target "${CMAKE_MATCH_1}")
            if(NOT _target IN_LIST _colors)
                _tokens_fail("colour token ${_name} (${_theme}) names "
                             "{${_target}}, which is no colour token")
            endif()
            set(_target_${_name} "${_target}")
            list(APPEND _pending "${_name}")
            continue()
        endif()
        _color(_initialiser "${_value}" "${_name} (${_theme})")
        string(TOUPPER "${_value}" _shown)
        string(APPEND _out "inline constexpr Color k${_camel_name}${_initialiser};  // ${_shown}\n")
        set(_declared_${_theme}_${_name} TRUE)
    endforeach()
    list(LENGTH _pending _left)
    while(_left GREATER 0)
        set(_still "")
        foreach(_name IN LISTS _pending)
            set(_target "${_target_${_name}}")
            if(NOT DEFINED _declared_${_theme}_${_target})
                list(APPEND _still "${_name}")
                continue()
            endif()
            _camel(_camel_name "${_name}")
            _camel(_camel_target "${_target}")
            string(APPEND _out "inline constexpr const Color& k${_camel_name} = k${_camel_target};  // {${_target}}\n")
            set(_declared_${_theme}_${_name} TRUE)
        endforeach()
        if(_still STREQUAL _pending)
            string(REPLACE ";" ", " _cycle "${_still}")
            _tokens_fail("the aliases of ${_theme} name each other in a "
                         "cycle: ${_cycle}")
        endif()
        set(_pending "${_still}")
        list(LENGTH _pending _left)
    endwhile()
    string(APPEND _out "\n}  // namespace ${_theme}\n")
endforeach()

# The palette: a member per colour token, its usage as its comment.
string(APPEND _out "\n// A theme's colours: a member per colour token, in the order of tokens.json.\nstruct Palette {\n")
foreach(_name IN LISTS _colors)
    string(REPLACE "-" "_" _member "${_name}")
    _comment(_text "    " "${_name} -- ${_usage_${_name}}")
    string(APPEND _out "${_text}    Color ${_member};\n")
endforeach()
string(APPEND _out "};\n")
foreach(_theme IN LISTS _themes)
    _camel(_camel_theme "${_theme}")
    string(APPEND _out "\ninline constexpr Palette k${_camel_theme}{\n")
    foreach(_name IN LISTS _colors)
        _camel(_camel_name "${_name}")
        string(APPEND _out "    ${_theme}::k${_camel_name},\n")
    endforeach()
    string(APPEND _out "};\n")
endforeach()
string(APPEND _out "\nconstexpr const Palette& PaletteFor(Theme theme) {\n    switch (theme) {\n")
foreach(_theme IN LISTS _themes)
    _camel(_camel_theme "${_theme}")
    string(APPEND _out "        case Theme::k${_camel_theme}:\n            return k${_camel_theme};\n")
endforeach()
list(GET _themes 0 _first_theme)
_camel(_camel_theme "${_first_theme}")
string(APPEND _out "    }\n    return k${_camel_theme};\n}\n")

# Every token by its name.
string(APPEND _out "
// Every colour token by its name in tokens.json, in its order: the member of
// Palette that holds it and its constant in each theme, in the order of Theme
// (an alias's is the constant it names).
struct ColorToken {
    const char* name;
    Color Palette::*member;
    const Color* by_theme[kThemeCount];
};
inline constexpr ColorToken kColorTokens[] = {
")
foreach(_name IN LISTS _colors)
    string(REPLACE "-" "_" _member "${_name}")
    _camel(_camel_name "${_name}")
    set(_pointers "")
    set(_separator "")
    foreach(_theme IN LISTS _themes)
        string(APPEND _pointers "${_separator}&${_theme}::k${_camel_name}")
        set(_separator ", ")
    endforeach()
    string(APPEND _out "    {\"${_name}\", &Palette::${_member}, {${_pointers}}},\n")
endforeach()
string(APPEND _out "};

// Every other token by its group and its name in tokens.json: the groups in
// alphabetical order (CMake's reader sorts the keys of an object), the tokens
// of a group in the file's order.
struct DimensionToken {
    const char* group;
    const char* name;
    double value;
};
inline constexpr DimensionToken kDimensionTokens[] = {
")
foreach(_name IN LISTS _dimensions)
    string(APPEND _out "    {\"${_group_of_${_name}}\", \"${_name}\", ${_constant_of_${_name}}},\n")
endforeach()
string(APPEND _out "};

}  // namespace ui::tokens
// clang-format on
")

list(LENGTH _dimensions _dimension_count)

# ---- The site's stylesheet (JT5) ----
# _css_comment(<out> <text>) -- " /* text */", refused if the text would
# close the comment early.
function(_css_comment out text)
    if(text MATCHES "\\*/")
        _tokens_fail("a usage holds */, which would close its CSS comment: "
                     "${text}")
    endif()
    string(REGEX REPLACE "[\r\n\t]+" " " text "${text}")
    set(${out} " /* ${text} */" PARENT_SCOPE)
endfunction()

if(DEFINED CSS AND NOT CSS STREQUAL "")
    # The file's SHA-256 in the first line: in the site's repository, the
    # stylesheet says which tokens.json it comes from.
    file(SHA256 "${TOKENS}" _tokens_sha)
    string(SUBSTRING "${_tokens_sha}" 0 16 _tokens_sha)
    set(_css "/* Generated from CUTMACHINE's design/tokens.json (SHA-256 ${_tokens_sha}...) by cmake/UiTokens.cmake, JETONS-2026-11 JT5 -- do not edit. */\n")
    set(_first TRUE)
    foreach(_theme IN LISTS _themes)
        if(_first)
            string(APPEND _css ":root, [data-theme=\"${_theme}\"] {\n")
        else()
            string(APPEND _css "[data-theme=\"${_theme}\"] {\n")
        endif()
        foreach(_name IN LISTS _colors)
            set(_value "${_value_${_theme}_${_name}}")
            if(_value MATCHES "^{(.*)}$")
                set(_value "var(--${CMAKE_MATCH_1})")
            else()
                string(TOLOWER "${_value}" _value)
            endif()
            set(_note "")
            if(_first)
                _css_comment(_note "${_usage_${_name}}")
            endif()
            string(APPEND _css "  --${_name}: ${_value};${_note}\n")
        endforeach()
        string(APPEND _css "}\n")
        set(_first FALSE)
    endforeach()

    string(APPEND _css ":root {\n")
    foreach(_name IN LISTS _dimensions)
        _css_comment(_note "${_dimension_usage_${_name}}")
        string(APPEND _css "  --${_name}: ${_px_of_${_name}};${_note}\n")
    endforeach()
    string(JSON _family_count ERROR_VARIABLE _error LENGTH "${_json}" type families)
    if(_error)
        _tokens_fail("type.families is missing")
    endif()
    math(EXPR _last_family "${_family_count} - 1")
    foreach(_index RANGE ${_last_family})
        string(JSON _family MEMBER "${_json}" type families ${_index})
        _check_name("${_family}" "font family")
        _get(_stack type families ${_family})
        string(APPEND _css "  --font-${_family}: ${_stack};\n")
    endforeach()
    _length(_group_count type groups)
    math(EXPR _last_type_group "${_group_count} - 1")
    foreach(_group_index RANGE ${_last_type_group})
        _get(_family type groups ${_group_index} family)
        _length(_style_count type groups ${_group_index} styles)
        math(EXPR _last_style "${_style_count} - 1")
        foreach(_style_index RANGE ${_last_style})
            set(_path type groups ${_group_index} styles ${_style_index})
            _get(_style ${_path} name)
            _check_name("${_style}" "type style")
            _get(_size ${_path} fontSize)
            _get(_line ${_path} lineHeight)
            _get(_weight ${_path} fontWeight)
            _get(_usage ${_path} usage)
            _css_comment(_note "${_usage}")
            string(APPEND _css "  --text-${_style}: ${_weight} ${_size}/${_line} var(--font-${_family});${_note}\n")
        endforeach()
    endforeach()
    string(APPEND _css "}\n")

    _length(_font_count type fonts)
    math(EXPR _last_font "${_font_count} - 1")
    foreach(_index RANGE ${_last_font})
        _get(_family type fonts ${_index} family)
        _get(_file type fonts ${_index} file)
        _get(_weight type fonts ${_index} weight)
        if(_file MATCHES "\\.woff2$")
            set(_format "woff2")
        elseif(_file MATCHES "\\.woff$")
            set(_format "woff")
        elseif(_file MATCHES "\\.ttf$")
            set(_format "truetype")
        elseif(_file MATCHES "\\.otf$")
            set(_format "opentype")
        else()
            _tokens_fail("font file ${_file} is neither woff2, woff, ttf nor otf")
        endif()
        string(APPEND _css "@font-face {
  font-family: \"${_family}\";
  src: url(\"${_file}\") format(\"${_format}\");
  font-weight: ${_weight};
  font-style: normal;
  font-display: swap;
}
")
    endforeach()
endif()

if(CHECK)
    # JT4 -- compare, write nothing: the header committed has to be the one
    # this file gives, byte for byte.
    set(_committed "")
    if(EXISTS "${HEADER}")
        file(READ "${HEADER}" _committed)
    endif()
    if(NOT _committed STREQUAL _out)
        set(_fresh_note "")
        if(DEFINED FRESH AND NOT FRESH STREQUAL "")
            file(WRITE "${FRESH}" "${_out}")
            set(_fresh_note " The header it gives is written to ${FRESH}.")
        endif()
        message(FATAL_ERROR
            "UiTokens.cmake: ${HEADER} does not match ${TOKENS}. Neither is "
            "edited by hand: replace design/tokens.json whole from the design "
            "system, run `cmake -P cmake/UiTokens.cmake` from the "
            "repository's root, and commit both (design/README.md)."
            "${_fresh_note}")
    endif()
    message(STATUS "UiTokens.cmake: ${HEADER} matches ${TOKENS}")
    if(DEFINED CSS AND NOT CSS STREQUAL "" AND EXISTS "${CSS}")
        file(READ "${CSS}" _committed_css)
        if(NOT _committed_css STREQUAL _css)
            message(FATAL_ERROR
                "UiTokens.cmake: ${CSS} does not match ${TOKENS}: run "
                "`cmake -DCSS=${CSS} -P cmake/UiTokens.cmake` and commit it.")
        endif()
        message(STATUS "UiTokens.cmake: ${CSS} matches ${TOKENS}")
    endif()
else()
    file(WRITE "${HEADER}" "${_out}")
    if(DEFINED CSS AND NOT CSS STREQUAL "")
        file(WRITE "${CSS}" "${_css}")
        message(STATUS "UiTokens.cmake: stylesheet written to ${CSS}")
    endif()
    message(STATUS "UiTokens.cmake: ${_color_count} colours in ${_theme_count} "
                   "themes and ${_dimension_count} dimensions, written to "
                   "${HEADER}")
endif()
