cmake_minimum_required(VERSION 3.16)
project(ats_open_ft8 LANGUAGES C CXX)

set(FT8_LIB "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/ft8_lib")
add_library(ats_ft8 STATIC
    ft8_decoder.cpp
    framed_fsk.cpp
    js8_compression.cpp
    keyboard_fsk.cpp
    mt63_decoder.cpp
    text_decoder.cpp
    packet_decoder.cpp
    wspr_decoder.cpp
    image_decoder.cpp
    pcm_decimator.cpp
    "${FT8_LIB}/common/monitor.c"
    "${FT8_LIB}/fft/kiss_fft.c"
    "${FT8_LIB}/fft/kiss_fftr.c"
    "${FT8_LIB}/ft8/constants.c"
    "${FT8_LIB}/ft8/crc.c"
    "${FT8_LIB}/ft8/decode.c"
    "${FT8_LIB}/ft8/ldpc.c"
    "${FT8_LIB}/ft8/message.c"
    "${FT8_LIB}/ft8/text.c"
)
target_include_directories(ats_ft8 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${FT8_LIB}")
target_compile_features(ats_ft8 PUBLIC cxx_std_17 PRIVATE c_std_99)
if(NOT MSVC)
    target_link_libraries(ats_ft8 PRIVATE m)
endif()

add_executable(ats-ft8-pcm pcm_main.cpp)
target_link_libraries(ats-ft8-pcm PRIVATE ats_ft8)
