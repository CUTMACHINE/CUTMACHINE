# TX4 -- the portable text measurer's two libraries, compiled from the
# pinned archives without their own build files: HarfBuzz from its one-file
# build (src/harfbuzz.cc), without FreeType, glib, ICU or Core Text, reading
# font files by mmap; libunibreak's line and grapheme breaking. Warnings of
# theirs are not ours to fix.
#
# Included by CMakeLists.txt and by headless/CMakeLists.txt once the pinned
# archives are available, so both builds compile the same files.
if(NOT harfbuzz_SOURCE_DIR OR NOT libunibreak_SOURCE_DIR)
    message(FATAL_ERROR
        "harfbuzz and libunibreak must be made available before CutmachineText.cmake")
endif()
add_library(cutmachine_harfbuzz STATIC "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc")
target_include_directories(cutmachine_harfbuzz SYSTEM PUBLIC
    "${harfbuzz_SOURCE_DIR}/src")
target_compile_definitions(cutmachine_harfbuzz PRIVATE
    HAVE_MMAP=1 HAVE_SYS_MMAN_H=1 HAVE_UNISTD_H=1)
target_compile_options(cutmachine_harfbuzz PRIVATE -w)
set_target_properties(cutmachine_harfbuzz PROPERTIES
    CXX_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON)

set(_cutmachine_unibreak "${libunibreak_SOURCE_DIR}/src")
add_library(cutmachine_unibreak STATIC
    "${_cutmachine_unibreak}/unibreakbase.c"
    "${_cutmachine_unibreak}/unibreakdef.c"
    "${_cutmachine_unibreak}/linebreak.c"
    "${_cutmachine_unibreak}/linebreakdata.c"
    "${_cutmachine_unibreak}/linebreakdef.c"
    "${_cutmachine_unibreak}/eastasianwidthdef.c"
    "${_cutmachine_unibreak}/emojidef.c"
    "${_cutmachine_unibreak}/graphemebreak.c")
target_include_directories(cutmachine_unibreak SYSTEM PUBLIC
    "${_cutmachine_unibreak}")
target_compile_options(cutmachine_unibreak PRIVATE -w)
set_target_properties(cutmachine_unibreak PROPERTIES
    POSITION_INDEPENDENT_CODE ON)
