cmake_minimum_required(VERSION 3.16)
project(ats_local_fm_pcm LANGUAGES CXX)

add_library(ats_local_fm_pcm STATIC icy_stream.cpp mp3_stream.cpp pcm_transport.cpp stream_decoder.cpp stream_headers.cpp hls_playlist.cpp fmp4_audio.cpp)
target_include_directories(ats_local_fm_pcm PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(ats_local_fm_pcm PUBLIC cxx_std_17)

add_executable(ats-local-fm-replay replay_main.cpp)
target_link_libraries(ats-local-fm-replay PRIVATE ats_local_fm_pcm)

add_library(ats_local_fm_waveform STATIC model/fm_waveform.cpp)
target_include_directories(ats_local_fm_waveform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/model")
target_compile_features(ats_local_fm_waveform PUBLIC cxx_std_17)

include(CTest)
if(BUILD_TESTING)
    add_executable(ats-station-playlist-test model/test_station_playlist.cpp)
    target_link_libraries(ats-station-playlist-test PRIVATE ats_local_fm_pcm)
    add_test(NAME station-playlist COMMAND ats-station-playlist-test)
    add_executable(ats-local-fm-waveform-test model/test_fm_waveform.cpp)
    target_link_libraries(ats-local-fm-waveform-test PRIVATE ats_local_fm_waveform)
    add_test(NAME local-fm-waveform COMMAND ats-local-fm-waveform-test)
endif()
