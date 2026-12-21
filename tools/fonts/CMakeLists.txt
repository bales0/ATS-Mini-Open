cmake_minimum_required(VERSION 3.20)
project(ats_font_verification LANGUAGES C CXX)

# Optional host verifier. Neither firmware build uses this target.
find_package(SDL2 CONFIG REQUIRED)
set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(LOVYANGFX_DIR "${ROOT}/.pio/libdeps/universal-n8r2/LovyanGFX"
    CACHE PATH "LovyanGFX 1.3.0 source directory")
set(LGFX "${LOVYANGFX_DIR}/src/lgfx")
file(GLOB LGFX_SOURCES CONFIGURE_DEPENDS
    "${LGFX}/Fonts/efont/*.c" "${LGFX}/Fonts/IPA/*.c" "${LGFX}/utility/*.c" "${LGFX}/v1/*.cpp")

add_executable(verify_fonts verify.cpp
    "${ROOT}/ats-mini/RadioFont.cpp" "${ROOT}/dsp/local_fm/icy_stream.cpp" ${LGFX_SOURCES})
target_compile_features(verify_fonts PRIVATE cxx_std_17)
target_compile_definitions(verify_fonts PRIVATE LGFX_SDL)
target_include_directories(verify_fonts PRIVATE "${ROOT}" "${ROOT}/ats-mini" "${LOVYANGFX_DIR}/src")
target_link_libraries(verify_fonts PRIVATE SDL2::SDL2)
if(WIN32)
    add_custom_command(TARGET verify_fonts POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:verify_fonts>)
endif()
