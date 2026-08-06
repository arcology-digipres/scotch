cmake_minimum_required(VERSION 3.20)
project(replay_tooling VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Default to an optimised build. Without this a plain `cmake -S . -B build`
# configures with no build type and thus no -O flag, which makes the encoder
# (rate control + motion search) roughly 5x slower. A single-config generator
# only; override with -DCMAKE_BUILD_TYPE=Debug when you need it.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
    message(STATUS "No CMAKE_BUILD_TYPE specified; defaulting to Release (-O3)")
endif()

add_library(replay STATIC
    src/replay_status.c
    src/replay_buffer.c
    src/replay_bitstream.c
    src/replay_ae7.c
    src/replay_type2.c
    src/replay_type23.c
    src/replay_ae7_write.c
    src/replay_movie.c
    src/replay_sound.c
    src/mb_encode.c
    src/mb_color.c
    src/mb_huffman.c
    src/mb_codec.c
    src/mb_frame_verify.c
    src/mb_motion.c
    src/mb_metrics.c
    src/mb_quality.c
    src/mb_rate_control.c
    src/mb_repeat.c
    src/codec_movingblocks.c
    src/codec_movingblockshq.c
    src/codec_supermovingblocks.c
    src/codec_movingblocksbeta.c
    src/codec_movinglines.c
    src/replay_nut.c
    src/replay_moviefs.c
    src/replay_tca.c
    src/replay_escape_adpcm.c
    src/replay_escape100.c
    src/replay_escape100_enc.c
    src/replay_escape122.c
    src/replay_escape122_enc.c
    src/replay_escape124.c
    src/replay_escape124_enc.c
    src/replay_escape130.c
    src/replay_escape130_enc.c
)

target_include_directories(replay PUBLIC include)

if(NOT MSVC)
    target_link_libraries(replay PUBLIC m)
endif()

if(MSVC)
    target_compile_options(replay PRIVATE /W4 /WX)
else()
    target_compile_options(replay PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

# --- Vendored ARMulator ARM emulator + sandbox/CodecIf harness -------------
#
# The vendored GDB/ARM Ltd "ARMulator" core (vendor/armulator) models the
# classic Acorn ARM memory semantics that Unicorn gets wrong. It is third-party
# C that does not build under this project's strict warning set, so it lives in
# its own library with warnings relaxed and strict aliasing disabled (its page
# table is accessed through aggressive type punning). MODET is required: the
# emulation loop's shared `donext` label is only defined when Thumb support is
# compiled in, even though no Thumb is ever executed here.
add_library(armulator STATIC
    vendor/armulator/armemu.c
    vendor/armulator/armemu32.c
    vendor/armulator/armsupp.c
    vendor/armulator/arminit.c
    vendor/armulator/armvirt.c
    vendor/armulator/armsim_harness.c
)
target_include_directories(armulator PUBLIC vendor/armulator include)
if(NOT MSVC)
    target_link_libraries(armulator PUBLIC m)
endif()
if(MSVC)
    target_compile_definitions(armulator PRIVATE MODET)
else()
    target_compile_options(armulator PRIVATE -w -fno-strict-aliasing)
    target_compile_definitions(armulator PRIVATE MODET)
endif()

# The reusable CodecIf decode layer (our code, strict warnings) sits on top of
# the sandbox and is shared by the cross-check tool and any future transcoder.
add_library(codecif STATIC src/replay_codecif.c)
target_link_libraries(codecif PUBLIC armulator)
target_include_directories(codecif PUBLIC include)
if(MSVC)
    target_compile_options(codecif PRIVATE /W4 /WX)
else()
    target_compile_options(codecif PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(replay-armsim tools/replay_armsim.c)
target_link_libraries(replay-armsim PRIVATE codecif)
if(NOT MSVC)
    target_compile_options(replay-armsim PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(replay-transcode tools/replay_transcode.c)
target_link_libraries(replay-transcode PRIVATE codecif replay)
if(NOT MSVC)
    target_compile_options(replay-transcode PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(replay-verify tools/replay_verify.c)
target_link_libraries(replay-verify PRIVATE replay)

add_executable(replay-encode tools/replay_encode.c)
target_link_libraries(replay-encode PRIVATE replay)

add_executable(replay-inspect tools/replay_inspect.c)
target_link_libraries(replay-inspect PRIVATE replay)

add_executable(replay-extract tools/replay_extract.c)
target_link_libraries(replay-extract PRIVATE replay)

add_executable(replay-join tools/replay_join.c)
target_link_libraries(replay-join PRIVATE replay)

if(NOT MSVC)
    target_compile_options(replay-verify PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
    target_compile_options(replay-encode PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
    target_compile_options(replay-inspect PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
    target_compile_options(replay-extract PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
    target_compile_options(replay-join PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

enable_testing()

function(add_replay_test name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE replay)
    if(NOT MSVC)
        target_compile_options(${name} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_executable(test_armsim_core tests/test_armsim_core.c)
target_link_libraries(test_armsim_core PRIVATE codecif)
if(NOT MSVC)
    target_compile_options(test_armsim_core PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_armsim_core COMMAND test_armsim_core)

# Every vendored decompressor module must initialise under the harness.
add_executable(test_codec_modules_init tests/test_codec_modules_init.c)
target_link_libraries(test_codec_modules_init PRIVATE codecif)
if(NOT MSVC)
    target_compile_options(test_codec_modules_init PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_codec_modules_init
    COMMAND test_codec_modules_init
        ${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs)

add_replay_test(test_replay_buffer tests/test_replay_buffer.c)
add_replay_test(test_replay_bitstream tests/test_replay_bitstream.c)
add_replay_test(test_replay_ae7 tests/test_replay_ae7.c)
add_replay_test(test_replay_ae7_write tests/test_replay_ae7_write.c)
add_replay_test(test_replay_sound tests/test_replay_sound.c)
add_replay_test(test_nut_mux tests/test_nut_mux.c)
add_replay_test(test_replay_moviefs tests/test_replay_moviefs.c)
add_replay_test(test_replay_escape_adpcm tests/test_replay_escape_adpcm.c)
add_replay_test(test_replay_escape100 tests/test_replay_escape100.c)
add_replay_test(test_escape100_encode tests/test_escape100_encode.c)

# Differential test: native Escape 100/102 decoder vs the vendored Decomp100/102
# ARM modules (the golden decoders), on synthetic path-covering frames.
add_executable(test_escape100_module tests/test_escape100_module.c)
target_link_libraries(test_escape100_module PRIVATE replay codecif)
if(NOT MSVC)
    target_compile_options(test_escape100_module PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp100/Decompress,ffd")
    add_test(NAME test_escape100_module_100 COMMAND test_escape100_module
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp100/Decompress,ffd" 256)
    set_tests_properties(test_escape100_module_100 PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp102/Decompress,ffd")
    add_test(NAME test_escape100_module_102 COMMAND test_escape100_module
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp102/Decompress,ffd" 258)
    set_tests_properties(test_escape100_module_102 PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_replay_test(test_replay_escape122 tests/test_replay_escape122.c)
add_replay_test(test_escape122_encode tests/test_escape122_encode.c)
add_replay_test(test_replay_escape124 tests/test_replay_escape124.c)
add_replay_test(test_escape124_encode tests/test_escape124_encode.c)
add_replay_test(test_replay_escape130 tests/test_replay_escape130.c)
add_replay_test(test_escape130_encode tests/test_escape130_encode.c)
add_replay_test(test_replay_tca tests/test_replay_tca.c)
add_replay_test(test_sound_adpcm_stereo tests/test_sound_adpcm_stereo.c)
add_replay_test(test_replay_type2 tests/test_replay_type2.c)
add_replay_test(test_replay_type23 tests/test_replay_type23.c)
add_replay_test(test_mb_huffman tests/test_mb_huffman.c)
add_replay_test(test_mb_codecs tests/test_mb_codecs.c)
add_replay_test(test_mb_motion tests/test_mb_motion.c)
add_replay_test(test_mb_encode tests/test_mb_encode.c)
add_replay_test(test_mb_metrics tests/test_mb_metrics.c)
add_replay_test(test_mb_quality tests/test_mb_quality.c)
add_replay_test(test_mb_rate_control tests/test_mb_rate_control.c)
add_replay_test(test_mb_repeat tests/test_mb_repeat.c)
add_replay_test(test_mb_color tests/test_mb_color.c)
add_replay_test(test_mb_color_complib tests/test_mb_color_complib.c)
add_replay_test(test_codec_supermovingblocks
    tests/test_codec_supermovingblocks.c)
add_replay_test(test_codec_movingblockshq
    tests/test_codec_movingblockshq.c)
add_replay_test(test_codec_movingblocks
    tests/test_codec_movingblocks.c)
add_replay_test(test_codec_movingblocksbeta
    tests/test_codec_movingblocksbeta.c)
add_replay_test(test_codec_movinglines
    tests/test_codec_movinglines.c)
add_replay_test(test_supermovingblocks_frame
    tests/test_supermovingblocks_frame.c)
add_replay_test(test_supermovingblocks_encoder
    tests/test_supermovingblocks_encoder.c)
add_replay_test(test_supermovingblocks_stationary
    tests/test_supermovingblocks_stationary.c)
add_replay_test(test_supermovingblocks_temporal
    tests/test_supermovingblocks_temporal.c)
add_replay_test(test_supermovingblocks_spatial
    tests/test_supermovingblocks_spatial.c)
add_replay_test(test_supermovingblocks_split
    tests/test_supermovingblocks_split.c)
add_replay_test(test_supermovingblocks_split_motion
    tests/test_supermovingblocks_split_motion.c)
add_replay_test(test_supermovingblocks_trace
    tests/test_supermovingblocks_trace.c)

add_executable(make_decomp19_crosscheck_fixtures
    tests/make_decomp19_crosscheck_fixtures.c)
target_link_libraries(make_decomp19_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_decomp19_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(make_decomp17_crosscheck_fixtures
    tests/make_decomp17_crosscheck_fixtures.c)
target_link_libraries(make_decomp17_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_decomp17_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(make_decomp7_crosscheck_fixtures
    tests/make_decomp7_crosscheck_fixtures.c)
target_link_libraries(make_decomp7_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_decomp7_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(make_fullmovie_crosscheck_fixtures
    tests/make_fullmovie_crosscheck_fixtures.c)
target_link_libraries(make_fullmovie_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_fullmovie_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(make_decomp20_crosscheck_fixtures
    tests/make_decomp20_crosscheck_fixtures.c)
target_link_libraries(make_decomp20_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_decomp20_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_executable(make_movinglines_crosscheck_fixtures
    tests/make_movinglines_crosscheck_fixtures.c)
target_link_libraries(make_movinglines_crosscheck_fixtures PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_movinglines_crosscheck_fixtures PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_test(NAME test_replay_verify_cli
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_replay_verify_cli.sh
        $<TARGET_FILE:replay-verify>)
add_test(NAME test_replay_encode_cli
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_replay_encode_cli.sh
        $<TARGET_FILE:replay-encode>
        $<TARGET_FILE:replay-verify>)
add_test(NAME test_movinglines_cli
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_movinglines_cli.sh
        $<TARGET_FILE:replay-encode>)
add_test(NAME test_movinglines_container
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_movinglines_container.sh
        $<TARGET_FILE:replay-encode>
        $<TARGET_FILE:replay-inspect>)
add_test(NAME test_format19_corpus
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_format19_corpus.sh
        $<TARGET_FILE:replay-verify>)

# Native ARMulator decode of the format-19 corpus (no Python/Unicorn needed).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp19/Decompress,ffd")
    add_test(NAME test_armsim_corpus
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_armsim_corpus.sh
            $<TARGET_FILE:replay-armsim>
            ${CMAKE_CURRENT_SOURCE_DIR}/corpus/format19
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp19/Decompress,ffd")
    set_tests_properties(test_armsim_corpus PROPERTIES SKIP_RETURN_CODE 77)
endif()

# End-to-end transcoder check (skips unless the LionFish19 movie is present).
add_executable(transcode_frame_check tests/transcode_frame_check.c)
target_link_libraries(transcode_frame_check PRIVATE replay)
if(NOT MSVC)
    target_compile_options(transcode_frame_check PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_transcode
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode.sh
        $<TARGET_FILE:replay-transcode>
        $<TARGET_FILE:transcode_frame_check>
        "${CMAKE_CURRENT_SOURCE_DIR}/../LionFish19,ae7"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs"
        ${CMAKE_CURRENT_SOURCE_DIR}/corpus/format19)
set_tests_properties(test_transcode PROPERTIES SKIP_RETURN_CODE 77)

# Self-contained type-23 transcode check (synthetic movie; no assets needed).
add_executable(make_type23_movie tests/make_type23_movie.c)
target_link_libraries(make_type23_movie PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_type23_movie PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_transcode_type23
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_type23.sh
        $<TARGET_FILE:make_type23_movie>
        $<TARGET_FILE:replay-transcode>)

add_executable(make_audio_movie tests/make_audio_movie.c)
target_link_libraries(make_audio_movie PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_audio_movie PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_transcode_audio
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_audio.sh
        $<TARGET_FILE:make_audio_movie>
        $<TARGET_FILE:replay-transcode>)

# Sound-only movie (video format 0): no video track, no Decomp0 module.
add_executable(make_sound_only_movie tests/make_sound_only_movie.c)
target_link_libraries(make_sound_only_movie PRIVATE replay)
if(NOT MSVC)
    target_compile_options(make_sound_only_movie PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
add_test(NAME test_transcode_sound_only
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_sound_only.sh
        $<TARGET_FILE:make_sound_only_movie>
        $<TARGET_FILE:replay-transcode>)

# Real-world regression: !ARPlayer's DUMMY placeholder is a non-conforming
# sound-only movie (video format 0 with non-zero 120x96 dimensions, no sound).
add_test(NAME test_transcode_dummy
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_dummy.sh
        $<TARGET_FILE:replay-transcode>
        "${CMAKE_CURRENT_SOURCE_DIR}/corpus/container/dummy.ae7")

# Uncompressed-format decompressor route (runs Decomp23 under codecif).
add_test(NAME test_transcode_module23
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_module23.sh
        $<TARGET_FILE:make_type23_movie>
        $<TARGET_FILE:replay-transcode>
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp23/Decompress,ffd")
set_tests_properties(test_transcode_module23 PROPERTIES SKIP_RETURN_CODE 77)

# Block-rounding path: a 12-wide header over 16-wide frames forces the module
# route to round up to Decomp23's 16-pixel block and crop back.
add_test(NAME test_transcode_module23_rounding
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_module23_rounding.sh
        $<TARGET_FILE:make_type23_movie>
        $<TARGET_FILE:replay-transcode>
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp23/Decompress,ffd")
set_tests_properties(test_transcode_module23_rounding PROPERTIES SKIP_RETURN_CODE 77)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME test_direct_container
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_direct_container.sh
            $<TARGET_FILE:replay-encode>
            $<TARGET_FILE:replay-join>
            $<TARGET_FILE:replay-inspect>)
endif()
find_program(FFMPEG_EXECUTABLE ffmpeg)
if(FFMPEG_EXECUTABLE)
    add_test(NAME test_ffmpeg_pipe
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ffmpeg_pipe.sh
            ${FFMPEG_EXECUTABLE}
            $<TARGET_FILE:replay-encode>
            $<TARGET_FILE:replay-verify>)
    # NUT container round-trip: ffmpeg must demux the muxed output back to the
    # same video and audio replay-transcode produces in raw mode.
    add_test(NAME test_transcode_nut
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_transcode_nut.sh
            $<TARGET_FILE:make_audio_movie>
            $<TARGET_FILE:replay-transcode>
            ${FFMPEG_EXECUTABLE})
    set_tests_properties(test_transcode_nut PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(Python3_Interpreter_FOUND)
    add_test(NAME test_mb19_quality_sweep
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mb19_quality_sweep.sh
            ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/mb19_quality_sweep.py
            $<TARGET_FILE:replay-encode>
            $<TARGET_FILE:replay-verify>)
    add_test(NAME test_decomp19_unicorn
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp19_unicorn.sh
            ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py)
    set_tests_properties(test_decomp19_unicorn PROPERTIES SKIP_RETURN_CODE 77)

    set(DECOMP19_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp19/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-19 Decompress file")
    if(EXISTS "${DECOMP19_COMPILED}")
        add_test(NAME test_decomp19_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp19_compiled.sh
                $<TARGET_FILE:make_decomp19_crosscheck_fixtures>
                $<TARGET_FILE:replay-verify>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP19_COMPILED})
        add_test(NAME test_fullmovie_decomp19
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fullmovie_crosscheck.sh
                $<TARGET_FILE:make_fullmovie_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP19_COMPILED} 19 6y5uv)
        set_tests_properties(test_decomp19_compiled test_fullmovie_decomp19
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(DECOMP23_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp23/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-23 Decompress file")
    if(EXISTS "${DECOMP23_COMPILED}")
        add_test(NAME test_decomp23_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp23_compiled.sh
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP23_COMPILED})
        set_tests_properties(test_decomp23_compiled
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(DECOMP17_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp17/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-17 Decompress file")
    if(EXISTS "${DECOMP17_COMPILED}")
        add_test(NAME test_decomp17_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp17_compiled.sh
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP17_COMPILED})
        add_test(NAME test_decomp17_encoded
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp17_encoded.sh
                $<TARGET_FILE:make_decomp17_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP17_COMPILED})
        add_test(NAME test_fullmovie_decomp17
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fullmovie_crosscheck.sh
                $<TARGET_FILE:make_fullmovie_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP17_COMPILED} 17 yuv555)
        set_tests_properties(test_decomp17_compiled test_decomp17_encoded
            test_fullmovie_decomp17 PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(DECOMP7_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp7/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-7 Decompress file")
    if(EXISTS "${DECOMP7_COMPILED}")
        add_test(NAME test_decomp7_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp7_compiled.sh
                $<TARGET_FILE:make_decomp7_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP7_COMPILED})
        add_test(NAME test_fullmovie_decomp7
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fullmovie_crosscheck.sh
                $<TARGET_FILE:make_fullmovie_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP7_COMPILED} 7 yuv555)
        set_tests_properties(test_decomp7_compiled test_fullmovie_decomp7
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(DECOMP20_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp20/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-20 Decompress file")
    if(EXISTS "${DECOMP20_COMPILED}")
        add_test(NAME test_decomp20_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp20_compiled.sh
                $<TARGET_FILE:make_decomp20_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP20_COMPILED} old)
        add_test(NAME test_fullmovie_decomp20
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fullmovie_crosscheck.sh
                $<TARGET_FILE:make_fullmovie_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP20_COMPILED} 20 6y6uv)
        set_tests_properties(test_decomp20_compiled test_fullmovie_decomp20
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(DECOMP20NEW_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/Decomp20new/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn format-20 v0.05 (delta chroma) Decompress")
    if(EXISTS "${DECOMP20NEW_COMPILED}")
        add_test(NAME test_decomp20new_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_decomp20_compiled.sh
                $<TARGET_FILE:make_decomp20_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp19_unicorn.py
                ${DECOMP20NEW_COMPILED} new)
        set_tests_properties(test_decomp20new_compiled
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    set(MOVINGLINE_COMPILED
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/armovie-codecs/MovingLine/Decompress,ffd"
        CACHE FILEPATH "Compiled Acorn Moving Lines (type 1) Decompress file")
    if(EXISTS "${MOVINGLINE_COMPILED}")
        add_test(NAME test_movinglines_compiled
            COMMAND sh
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_movinglines_compiled.sh
                $<TARGET_FILE:make_movinglines_crosscheck_fixtures>
                ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/movinglines_unicorn.py
                ${MOVINGLINE_COMPILED})
        set_tests_properties(test_movinglines_compiled
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()
