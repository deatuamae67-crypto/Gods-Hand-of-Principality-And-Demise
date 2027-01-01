cmake_minimum_required(VERSION 3.20)
project(GodsHand VERSION 3.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(GH_ENABLE_GHX "Full GHX editor, writer and paged playback (extra dependencies)" OFF)
# Every build reads and writes GHX (the editor, the writer, paged playback):
# without GH_ENABLE_GHX's libraries, on the engine's own stand-ins for them
# (miniz, zstd, its SHA-256, the bzip2 and LZMA decoders) and RapidJSON's
# headers. They decode every codec; bzip2, XZ and LZMA2 are not encoded there.
option(GH_GHX_PORTABLE_FULL "Full GHX on the engine's own stand-ins when GH_ENABLE_GHX is off" ON)
option(GH_GHX_PORTABLE_READER "Enable ordinary GHX playback when the full GHX tools are off" ON)
if(GH_ENABLE_GHX OR GH_GHX_PORTABLE_FULL)
  set(GH_GHX_FULL ON)
else()
  set(GH_GHX_FULL OFF)
endif()
option(GH_GHX_BINARY_ENTROPY_RESEARCH "Build isolated binary entropy research test" OFF)
if(GH_GHX_BINARY_ENTROPY_RESEARCH AND NOT GH_ENABLE_GHX)
  message(FATAL_ERROR "GH_GHX_BINARY_ENTROPY_RESEARCH requires GH_ENABLE_GHX")
endif()
option(GH_BUILD_GAME "Build the game executable (needs raylib)" ON)
# The build for older Windows PCs (issue #36): Windows Vista on, 32-bit
# included, and graphics cards with OpenGL 2.1 only (Intel GMA / HD 2000-3000,
# DirectX 9/10 cards). The shaders are translated to GLSL 1.20 for it.
option(GH_WINDOWS_LEGACY "Build for Windows Vista (32-bit) and OpenGL 2.1 graphics cards" OFF)
# Windows 7's own build, apart from Vista's (issue #100): 64-bit, OpenGL 3.3,
# and only what Windows 7 has (the usual Windows build asks for Windows 10).
option(GH_WINDOWS_7 "Build for Windows 7 (64-bit, OpenGL 3.3)" OFF)
if(GH_WINDOWS_LEGACY AND GH_WINDOWS_7)
  message(FATAL_ERROR "GH_WINDOWS_LEGACY (Windows Vista) and GH_WINDOWS_7 are two builds: choose one")
endif()
# iPhone and iPad (issue #36): cmake -G Xcode -DCMAKE_SYSTEM_NAME=iOS (see the
# iOS job in .github/workflows/build.yml). raylib draws through SDL with
# OpenGL ES 2; the game is an app bundle, its files in the app's Documents.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(GH_IOS ON)
  add_compile_definitions(GH_IOS=1)
  enable_language(OBJC)
  enable_language(OBJCXX)
endif()
if(ANDROID OR GH_IOS)
  # Android (NDK toolchain): the game is libgodshand.so inside an APK, see android/.
  option(GH_BUILD_TESTS "Build the headless test executable" OFF)
else()
  option(GH_BUILD_TESTS "Build the headless test executable" ON)
endif()

find_package(Threads REQUIRED)

# Static MSVC runtime: the game runs without installing the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)

# The complete source package ships every library in third_party/: use those
# copies instead of downloading (the game then builds without internet).
foreach(dep IN ITEMS lua miniz pl_mpeg raylib sevenzip zstd rapidjson)
  string(TOUPPER ${dep} dep_upper)
  if(NOT FETCHCONTENT_SOURCE_DIR_${dep_upper} AND IS_DIRECTORY ${CMAKE_SOURCE_DIR}/third_party/${dep})
    set(FETCHCONTENT_SOURCE_DIR_${dep_upper} ${CMAKE_SOURCE_DIR}/third_party/${dep})
    message(STATUS "Using third_party/${dep}")
  endif()
endforeach()

# ---- Lua 5.4 (mod scripts) -----------------------------------------------------
# Compiled as C++ so script errors unwind with exceptions instead of longjmp.
# Set FETCHCONTENT_SOURCE_DIR_LUA to use a local checkout.
FetchContent_Declare(lua
  GIT_REPOSITORY https://github.com/lua/lua.git
  GIT_TAG v5.4.7
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(lua)  # no CMakeLists.txt upstream: this only downloads
set(GH_LUA_SOURCES)
foreach(f lapi lauxlib lbaselib lcode lcorolib lctype ldebug ldo ldump lfunc lgc llex lmathlib lmem
          lobject lopcodes lparser lstate lstring lstrlib ltable ltablib ltm lundump lutf8lib lvm lzio)
  list(APPEND GH_LUA_SOURCES ${lua_SOURCE_DIR}/${f}.c)
endforeach()
set_source_files_properties(${GH_LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(gh_lua STATIC ${GH_LUA_SOURCES})
target_include_directories(gh_lua PUBLIC ${lua_SOURCE_DIR})
# Names may use any UTF-8 letter, as in Psych's LuaJIT (mods have "äniName").
# LUA_FLOORN2I: a float given where Lua wants a whole number (string.sub,
# string.format's %d, math.randomseed...) is taken down to one, as LuaJIT
# takes it, instead of stopping the script with "number has no integer
# representation" (#104: HSB SYSTEM's fadeEvents.lua). Table keys and for
# loops are not touched by it.
target_compile_definitions(gh_lua PRIVATE LUA_UCID LUA_FLOORN2I=F2Ifloor)
if(GH_IOS)
  target_compile_definitions(gh_lua PRIVATE LUA_USE_IOS)  # os.execute: iOS has no system()
endif()
if(MSVC)
  target_compile_options(gh_lua PRIVATE /TP /W0)
  target_compile_definitions(gh_lua PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(gh_lua PRIVATE -w)
endif()

# ---- miniz (installing mods from .zip) ------------------------------------------
# Set FETCHCONTENT_SOURCE_DIR_MINIZ to use a local checkout.
FetchContent_Declare(miniz
  GIT_REPOSITORY https://github.com/richgel999/miniz.git
  GIT_TAG 3.0.2
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-add)  # we compile the four sources ourselves
FetchContent_MakeAvailable(miniz)
add_library(gh_miniz STATIC
  ${miniz_SOURCE_DIR}/miniz.c ${miniz_SOURCE_DIR}/miniz_tdef.c
  ${miniz_SOURCE_DIR}/miniz_tinfl.c ${miniz_SOURCE_DIR}/miniz_zip.c)
target_include_directories(gh_miniz PUBLIC ${miniz_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/cmake)
if(MSVC)
  target_compile_definitions(gh_miniz PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(gh_miniz PRIVATE -w)
endif()

# ---- 7-Zip's C decoder (installing mods from .7z, issue #104) ----------------------
# Igor Pavlov's LZMA SDK in 7-Zip's sources: the .7z reader with LZMA, LZMA2,
# PPMd, BCJ/BCJ2 and Delta (public domain). Set FETCHCONTENT_SOURCE_DIR_SEVENZIP
# to use a local checkout.
FetchContent_Declare(sevenzip
  GIT_REPOSITORY https://github.com/ip7z/7zip.git
  GIT_TAG 25.01
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-add)  # its C decoder alone, compiled below
FetchContent_MakeAvailable(sevenzip)
set(GH_7Z_C ${sevenzip_SOURCE_DIR}/C)
add_library(gh_7z STATIC
  ${GH_7Z_C}/7zAlloc.c ${GH_7Z_C}/7zArcIn.c ${GH_7Z_C}/7zBuf.c ${GH_7Z_C}/7zBuf2.c ${GH_7Z_C}/7zCrc.c
  ${GH_7Z_C}/7zCrcOpt.c ${GH_7Z_C}/7zDec.c ${GH_7Z_C}/7zFile.c ${GH_7Z_C}/7zStream.c ${GH_7Z_C}/Alloc.c
  ${GH_7Z_C}/Bcj2.c ${GH_7Z_C}/Bra.c ${GH_7Z_C}/Bra86.c ${GH_7Z_C}/BraIA64.c ${GH_7Z_C}/CpuArch.c
  ${GH_7Z_C}/Delta.c ${GH_7Z_C}/Lzma2Dec.c ${GH_7Z_C}/LzmaDec.c ${GH_7Z_C}/Ppmd7.c ${GH_7Z_C}/Ppmd7Dec.c)
target_include_directories(gh_7z PUBLIC ${GH_7Z_C})
target_compile_definitions(gh_7z PUBLIC Z7_PPMD_SUPPORT Z7_EXTRACT_ONLY)
if(MSVC)
  target_compile_definitions(gh_7z PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(gh_7z PRIVATE /W0)
else()
  target_compile_options(gh_7z PRIVATE -w)
endif()

# ---- zstd (reading .thr charts packed with Zstandard) ------------------------------
# Portable C decoder and compressor. Set FETCHCONTENT_SOURCE_DIR_ZSTD to use a
# local checkout.
FetchContent_Declare(zstd
  GIT_REPOSITORY https://github.com/facebook/zstd.git
  GIT_TAG v1.5.6
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-add)  # we compile the sources ourselves
FetchContent_MakeAvailable(zstd)
add_library(gh_zstd STATIC
  ${zstd_SOURCE_DIR}/lib/common/debug.c ${zstd_SOURCE_DIR}/lib/common/entropy_common.c
  ${zstd_SOURCE_DIR}/lib/common/error_private.c ${zstd_SOURCE_DIR}/lib/common/fse_decompress.c
  ${zstd_SOURCE_DIR}/lib/common/xxhash.c ${zstd_SOURCE_DIR}/lib/common/zstd_common.c
  ${zstd_SOURCE_DIR}/lib/decompress/huf_decompress.c ${zstd_SOURCE_DIR}/lib/decompress/zstd_ddict.c
  ${zstd_SOURCE_DIR}/lib/decompress/zstd_decompress.c ${zstd_SOURCE_DIR}/lib/decompress/zstd_decompress_block.c)
target_include_directories(gh_zstd PUBLIC ${zstd_SOURCE_DIR}/lib)
target_compile_definitions(gh_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0)
# ghx_split.cpp uses compression contexts even in minimal reader builds.
file(GLOB GH_ZSTD_COMPRESS CONFIGURE_DEPENDS "${zstd_SOURCE_DIR}/lib/compress/*.c")
target_sources(gh_zstd PRIVATE ${GH_ZSTD_COMPRESS}
  ${zstd_SOURCE_DIR}/lib/common/pool.c ${zstd_SOURCE_DIR}/lib/common/threading.c)
if(MSVC)
  target_compile_options(gh_zstd PRIVATE /W0)
else()
  target_compile_options(gh_zstd PRIVATE -w)
endif()

# ---- pl_mpeg (MPEG-1 video for cutscenes) -----------------------------------------
# Set FETCHCONTENT_SOURCE_DIR_PL_MPEG to use a local checkout.
FetchContent_Declare(pl_mpeg
  GIT_REPOSITORY https://github.com/phoboslab/pl_mpeg.git
  GIT_TAG c871f2be022ece7ef4f64230b4fb8e1fb9eb6023
  SOURCE_SUBDIR do-not-add)  # single header, included by src/video.cpp
FetchContent_MakeAvailable(pl_mpeg)

# The fork's single native GHX implementation is configured below.
# Upstream's portable shims need a separate compatibility port; never link
# two implementations of the same ghx::Reader symbols.

# ---- engine core: pure C++, no window/audio dependency ----------------------
add_library(gh_core STATIC
  src/json.cpp
  src/chart.cpp
  src/chart_stream.cpp
  src/chart_binary.cpp
  src/bigit_chart.cpp
  src/basegame.cpp
  src/builtin_events.cpp
  src/shader_glsl.cpp
  src/glsl_types.cpp
  src/effects.cpp
  src/hscript.cpp
  src/hscript_bridge.cpp
  src/session.cpp
  src/rating_names.cpp
  src/count.cpp
  src/count_charts.cpp
  src/json_merge.cpp
  src/thr_chart.cpp
  src/adr_chart.cpp
  src/chart_midi.cpp
  src/ghx_chart.cpp
  src/ghx_listed.cpp
  src/ghx_split.cpp
  src/ghx_cm.cpp
  src/ghx_pages.cpp
  src/synth.cpp
  src/composer.cpp
  src/psych.cpp
  src/animate_atlas.cpp
  src/scene.cpp
  src/song_scan.cpp
  src/flp_import.cpp
  src/flp_song.cpp
  src/flp_count.cpp
  src/sniff.cpp
  src/lua_host.cpp
  src/replay.cpp
  src/mod_install.cpp
  src/sevenzip.cpp
  src/dialogue.cpp
  src/weeks.cpp
  src/mod_sync.cpp
  src/mp_net.cpp
  src/mp_room.cpp
  src/voice_codec.cpp
  src/zst_file.cpp
  src/vfs.cpp
  src/mods_list.cpp
  src/char_files.cpp
  src/sha256.cpp
  src/sha256_many.cpp
  src/updater.cpp
  src/discord_rpc.cpp
  src/forge_music.cpp
  src/note_colors.cpp
  src/note_splash.cpp
  src/chart_tools.cpp
  src/planck_time.cpp
  src/media_files.cpp
  src/lzma_dec.cpp
  src/i18n.cpp
  src/autochart.cpp
  src/note_raster.cpp
  src/frame_pacer.cpp
  src/spectrum.cpp
  src/android_encoder.cpp
)
target_include_directories(gh_core PUBLIC src)
# The note renderer's inner loop in assembly: x86-64 (SSE2; GAS syntax for
# GCC and Clang, MASM for MSVC) and ARM64 (NEON; Android, Apple Silicon, ARM
# Linux). Other processors use the C++ version. On macOS the processor is the
# one built for (an Intel build made on Apple Silicon is x86_64), and a build
# for both at once uses the C++ version.
set(GH_TARGET_CPU "${CMAKE_SYSTEM_PROCESSOR}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
  list(LENGTH CMAKE_OSX_ARCHITECTURES GH_OSX_ARCH_COUNT)
  if(GH_OSX_ARCH_COUNT EQUAL 1)
    set(GH_TARGET_CPU "${CMAKE_OSX_ARCHITECTURES}")
  else()
    set(GH_TARGET_CPU "universal")
  endif()
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND GH_TARGET_CPU MATCHES "^(x86_64|AMD64|amd64|x64|X64)$")
  if(MSVC)
    enable_language(ASM_MASM)
    target_sources(gh_core PRIVATE src/asm/blend_x64.asm)
  else()
    enable_language(ASM)
    target_sources(gh_core PRIVATE src/asm/blend_x64.S)
  endif()
  target_compile_definitions(gh_core PRIVATE GH_X86_ASM=1)
  message(STATUS "Note renderer: x86-64 assembly")
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT MSVC AND GH_TARGET_CPU MATCHES "^(aarch64|arm64|ARM64)$")
  enable_language(ASM)
  target_sources(gh_core PRIVATE src/asm/blend_arm64.S)
  target_compile_definitions(gh_core PRIVATE GH_ARM_ASM=1)
  message(STATUS "Note renderer: ARM64 assembly")
endif()
target_link_libraries(gh_core PUBLIC Threads::Threads gh_lua gh_miniz gh_7z gh_zstd)
if(WIN32)
  target_link_libraries(gh_core PUBLIC ws2_32)  # multiplayer's sockets (issue #206)
endif()
if(GH_ENABLE_GHX)
  find_package(ZLIB REQUIRED)
  find_package(BZip2 REQUIRED)
  find_package(LibLZMA REQUIRED)
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
  find_path(GH_RAPIDJSON_INCLUDE_DIR rapidjson/reader.h REQUIRED)
  set(RAPIDJSON_INCLUDE_DIR "${GH_RAPIDJSON_INCLUDE_DIR}")
  include(third_party/ghx/cmake/RapidJsonStack.cmake)
  set(GH_RAPIDJSON_INCLUDE_DIR "${GHX_RAPIDJSON_INCLUDE_DIR}")
  add_library(ghx_reader STATIC third_party/ghx/src/codec.cpp third_party/ghx/src/binary_entropy_research.cpp third_party/ghx/src/reader.cpp third_party/ghx/src/temporal.cpp third_party/ghx/src/encoder.cpp third_party/ghx/src/writer.cpp third_party/ghx/src/import.cpp)
  target_include_directories(ghx_reader PUBLIC third_party/ghx/include PRIVATE ${GH_RAPIDJSON_INCLUDE_DIR})
  target_link_libraries(ghx_reader PRIVATE Threads::Threads ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA OpenSSL::Crypto gh_zstd)
  # Both paged gameplay and the ordinal tests use this one explicit reader.
  target_sources(ghx_reader PRIVATE
    third_party/ghx/src/strict_transport.cpp third_party/ghx/src/strict_envelope.cpp
    third_party/ghx/src/mapped_payload_research.cpp third_party/ghx/src/explicit_id_research.cpp)
  find_path(GHX_BROTLI_INCLUDE_DIR brotli/decode.h)
  find_library(GHX_BROTLI_DECODER_LIBRARY NAMES brotlidec brotlidec-static brotlidec_static libbrotlidec)
  find_library(GHX_BROTLI_COMMON_LIBRARY NAMES brotlicommon brotlicommon-static brotlicommon_static libbrotlicommon)
  if(GHX_BROTLI_INCLUDE_DIR AND GHX_BROTLI_DECODER_LIBRARY AND GHX_BROTLI_COMMON_LIBRARY)
    target_include_directories(ghx_reader PRIVATE ${GHX_BROTLI_INCLUDE_DIR})
    target_link_libraries(ghx_reader PRIVATE ${GHX_BROTLI_DECODER_LIBRARY} ${GHX_BROTLI_COMMON_LIBRARY})
    target_compile_definitions(ghx_reader PRIVATE GHX_EXPLICIT_BROTLI=1)
    if(GH_GHX_BINARY_ENTROPY_RESEARCH)
      find_library(GHX_BROTLI_ENCODER_LIBRARY NAMES brotlienc brotlienc-static brotlienc_static libbrotlienc)
      if(GHX_BROTLI_ENCODER_LIBRARY)
        target_link_libraries(ghx_reader PRIVATE ${GHX_BROTLI_ENCODER_LIBRARY} ${GHX_BROTLI_COMMON_LIBRARY})
        target_compile_definitions(ghx_reader PRIVATE GHX_EXPLICIT_BROTLI_ENCODE=1)
      endif()
    endif()
  else()
    message(STATUS "Brotli unavailable. GHXS files using Brotli will be refused.")
  endif()
  if(GH_GHX_BINARY_ENTROPY_RESEARCH)
    # Share the tag 40 implementation with the ordinary game reader.
    add_executable(ghx-binary-entropy-research-test
      tests/ghx_binary_entropy_research_test.cpp
      third_party/ghx/src/multisymbol_entropy_research.cpp
      third_party/ghx/src/entropy_selection_research.cpp)
    target_link_libraries(ghx-binary-entropy-research-test PRIVATE ghx_reader)
    add_executable(ghx-compact-entropy-index-test
      tests/ghx_compact_entropy_index_test.cpp
      third_party/ghx/src/compact_entropy_index_research.cpp)
    target_link_libraries(ghx-compact-entropy-index-test PRIVATE ghx_reader)
    add_executable(ghx-embedded-ordinal-research-test
      tests/ghx_embedded_ordinal_research_test.cpp
      third_party/ghx/src/ghxo_research.cpp
      third_party/ghx/src/compact_global_ordinal.cpp
      third_party/ghx/src/compact_entropy_index_research.cpp
      third_party/ghx/src/multisymbol_entropy_research.cpp
      third_party/ghx/src/indexed_multisymbol_entropy_research.cpp
      third_party/ghx/src/indexed_entropy_research.cpp)
    target_link_libraries(ghx-embedded-ordinal-research-test PRIVATE ghx_reader OpenSSL::Crypto ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA gh_zstd)
    add_executable(ghx-indexed-multisymbol-research-test
      tests/ghx_indexed_multisymbol_research_test.cpp
      third_party/ghx/src/indexed_multisymbol_entropy_research.cpp
      third_party/ghx/src/indexed_entropy_research.cpp
      third_party/ghx/src/mapped_payload_research.cpp
      third_party/ghx/src/multisymbol_entropy_research.cpp
      third_party/ghx/src/compact_entropy_index_research.cpp)
    target_link_libraries(ghx-indexed-multisymbol-research-test PRIVATE ghx_reader OpenSSL::Crypto)
  endif()
  target_link_libraries(gh_core PUBLIC ghx_reader)
  target_compile_definitions(gh_core PUBLIC GH_ENABLE_GHX=1)
  target_sources(gh_core PRIVATE src/ghx_paged.cpp src/ghx_paged_session.cpp src/session_paged.cpp src/ghx_view.cpp src/ghx_editor.cpp)
  add_executable(ghx-paged-play tools/ghx_paged_play_main.cpp)
  target_link_libraries(ghx-paged-play PRIVATE gh_core)
  add_executable(ghx-edit tools/ghx_edit_main.cpp)
  target_link_libraries(ghx-edit PRIVATE gh_core)
  add_executable(ghx-scale-generate tools/ghx_scale_generate_main.cpp)
  target_link_libraries(ghx-scale-generate PRIVATE gh_core)
  add_executable(ghx-builtin-charts EXCLUDE_FROM_ALL tests/ghx_builtin_charts.cpp)
  target_link_libraries(ghx-builtin-charts PRIVATE gh_core)
  add_executable(ghx-pages tools/ghx_pages_main.cpp)
  target_link_libraries(ghx-pages PRIVATE gh_core)
elseif(GH_GHX_PORTABLE_FULL)
  # The whole GHX library on the engine's stand-ins (third_party/ghx/shim):
  # objects of gh_core, as the SHA-256 stand-in is the engine's own. The shims
  # stay out of the rest of the game's include search path.
  FetchContent_Declare(rapidjson
    GIT_REPOSITORY https://github.com/Tencent/rapidjson.git
    GIT_TAG 297637bc0a0f00dc504dbc1a47ebdaa577f8ae19
    GIT_SUBMODULES ""
    SOURCE_SUBDIR do-not-add)  # headers only
  FetchContent_MakeAvailable(rapidjson)
  set(RAPIDJSON_INCLUDE_DIR "${rapidjson_SOURCE_DIR}/include")
  include(third_party/ghx/cmake/RapidJsonStack.cmake)
  set(GHX_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ghx)
  add_library(ghx_portable OBJECT
    ${GHX_DIR}/src/codec.cpp ${GHX_DIR}/src/binary_entropy_research.cpp ${GHX_DIR}/src/reader.cpp
    ${GHX_DIR}/src/temporal.cpp ${GHX_DIR}/src/encoder.cpp ${GHX_DIR}/src/writer.cpp ${GHX_DIR}/src/import.cpp
    ${GHX_DIR}/src/strict_transport.cpp ${GHX_DIR}/src/strict_envelope.cpp
    ${GHX_DIR}/src/mapped_payload_research.cpp ${GHX_DIR}/src/explicit_id_research.cpp
    ${GHX_DIR}/shim/bzip2.cpp ${GHX_DIR}/shim/lzma.cpp ${GHX_DIR}/shim/openssl.cpp)
  target_include_directories(ghx_portable BEFORE PRIVATE ${GHX_DIR}/shim)
  target_include_directories(ghx_portable PUBLIC ${GHX_DIR}/include
                             PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${GHX_RAPIDJSON_INCLUDE_DIR})
  target_compile_definitions(ghx_portable PRIVATE GHX_PORTABLE_CODECS=1)
  target_link_libraries(ghx_portable PRIVATE Threads::Threads gh_miniz gh_zstd)
  if(MSVC)
    target_compile_options(ghx_portable PRIVATE /utf-8 /bigobj)
  endif()
  target_link_libraries(gh_core PUBLIC ghx_portable)
  target_compile_definitions(gh_core PUBLIC GH_ENABLE_GHX=1)
  target_sources(gh_core PRIVATE src/ghx_paged.cpp src/ghx_paged_session.cpp src/session_paged.cpp src/ghx_view.cpp src/ghx_editor.cpp)
else()
  # ghx_listed.cpp always needs Reader and decode_block, even when
  # ordinary GHX playback is disabled. Keep playback opt-in below.
  # The full target above owns the only reader if requested. Keep the
  # decoder shims out of the rest of the game's include search path.
  set(GHX_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ghx)
  add_library(ghx_portable OBJECT
    ${GHX_DIR}/src/reader.cpp ${GHX_DIR}/src/temporal.cpp
    ${GHX_DIR}/src/codec.cpp ${GHX_DIR}/src/binary_entropy_research.cpp
    ${GHX_DIR}/shim/bzip2.cpp ${GHX_DIR}/shim/lzma.cpp ${GHX_DIR}/shim/openssl.cpp)
  target_include_directories(ghx_portable BEFORE PRIVATE ${GHX_DIR}/shim)
  target_include_directories(ghx_portable PUBLIC ${GHX_DIR}/include PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Always compile the decoder with its lightweight JSON implementation.
  # Only advertise ordinary playback to consumers when requested.
  # miniz needs the portable preset-dictionary decoder in reader.cpp.
  target_compile_definitions(ghx_portable PRIVATE GH_GHX_PORTABLE_READER=1 GHX_PORTABLE_CODECS=1)
  if(GH_GHX_PORTABLE_READER)
    target_compile_definitions(ghx_portable INTERFACE GH_GHX_PORTABLE_READER=1)
  endif()
  target_link_libraries(ghx_portable PRIVATE Threads::Threads gh_miniz gh_zstd)
  if(MSVC)
    target_compile_options(ghx_portable PRIVATE /utf-8)
  endif()
  target_link_libraries(gh_core PUBLIC ghx_portable)
endif()
if(MSVC)
  target_compile_options(gh_core PRIVATE /W3 /utf-8)
else()
  target_compile_options(gh_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(GH_BUILD_TESTS)
  add_executable(gh_tests tests/tests.cpp tests/psych_tests.cpp tests/scan_tests.cpp tests/update_tests.cpp tests/raster_tests.cpp
                 tests/pacer_tests.cpp tests/editor_tests.cpp tests/ghx_tests.cpp
                 tests/media_tests.cpp tests/vfs_tests.cpp tests/mp_tests.cpp)
  target_link_libraries(gh_tests PRIVATE gh_core)
  if(MSVC)
    target_compile_options(gh_tests PRIVATE /utf-8)
  endif()
  target_compile_definitions(gh_tests PRIVATE GH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")  # the translation tables' tests
  enable_testing()
  # Keep the existing default gh_tests invocation, but isolate scanner tests
  # in CTest so a crash cannot hide the failures in later suites.
  add_test(NAME core COMMAND gh_tests --no-scan-tests)
  foreach(scan_case IN ITEMS
      testBinaryChartsInMods
      testPerDiffAudio
      testOldChartsPastGhx
      testFlStudio
      testSniffScreen
      testFlpSong
      testFlpWholeSong
      testFlpAccurateAndNaming
      testFlpCount
      testLzmaAndThreadripper
      testLanguages
      testPulseForgeStyle
      testMaxNotesCharts
      testCompressedJson
      testPulseForgeCharts
      testSongIcons
      testIutkCharts
      testRaidCharts
      testGhnCharts
      testJsonMerge
      testSplitCharts
      testRatingNames
      testThrCharts
      testAutoChartFiles
      testAudioSeconds
      testModLayouts
      testModsList
  )
    add_test(NAME scan_${scan_case} COMMAND gh_tests --scan-test ${scan_case})
    set_tests_properties(scan_${scan_case} PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
  endforeach()
  if(GH_GHX_FULL OR GH_GHX_PORTABLE_READER)
    add_executable(ghx_integration_test tests/ghx_integration_test.cpp)
    target_link_libraries(ghx_integration_test PRIVATE gh_core)
  endif()
  if(GH_GHX_PORTABLE_READER AND NOT GH_GHX_FULL)
    add_executable(ghx_portable_test tests/ghx_codec_test.cpp)
    target_link_libraries(ghx_portable_test PRIVATE gh_core)
    add_test(NAME ghx_portable_reader COMMAND ghx_portable_test)
  endif()
  if(GH_GHX_FULL)
    add_executable(ghx_codec_test tests/ghx_codec_test.cpp)
    if(GH_ENABLE_GHX)
      target_link_libraries(ghx_codec_test PRIVATE ghx_reader)
    else()
      target_link_libraries(ghx_codec_test PRIVATE gh_core)
      add_test(NAME ghx_codec COMMAND ghx_codec_test)
    endif()
    add_executable(ghx_editor_test tests/ghx_editor_test.cpp)
    target_link_libraries(ghx_editor_test PRIVATE gh_core)
    add_executable(ghx_page_test tests/ghx_page_test.cpp)
    target_link_libraries(ghx_page_test PRIVATE gh_core)
    add_executable(ghx_paged_gameplay_test tests/ghx_paged_gameplay_test.cpp)
    target_link_libraries(ghx_paged_gameplay_test PRIVATE gh_core)
    if(MSVC)
      # Numerous independent Session snapshots in this regression executable.
      # Each has arrays for 1024 lanes; avoid exhausting the default 1 MiB stack.
      target_link_options(ghx_paged_gameplay_test PRIVATE /STACK:16777216)
    endif()
  endif()
endif()

# ---- the game ----------------------------------------------------------------
if(GH_BUILD_GAME)
  # Fonts (SIL OFL, Apache 2.0) ship in assets/fonts; copies of the source without them
  # fetch the exact same files here. The game falls back to a built-in font.
  set(GH_FONT_COMMIT 5bb28733cec313b63fbd415b574b5ae35c8aa8b8)
  set(GH_FONTS
    "LuckiestGuy-Regular.ttf|apache/luckiestguy/LuckiestGuy-Regular.ttf|cfbdd68a039f92df51cf3721506af6242e64594c6325fe0bedbeff3fe385d980"
    "Rajdhani-Bold.ttf|ofl/rajdhani/Rajdhani-Bold.ttf|691470dd3286a14e9677940d0bf75796179841ba5215cbda1a2c8910a3226afd")
  foreach(entry IN LISTS GH_FONTS)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 font_name)
    list(GET parts 1 font_path)
    list(GET parts 2 font_hash)
    set(font_file ${CMAKE_SOURCE_DIR}/assets/fonts/${font_name})
    if(NOT EXISTS ${font_file})
      message(STATUS "Downloading font ${font_name}")
      file(DOWNLOAD https://raw.githubusercontent.com/google/fonts/${GH_FONT_COMMIT}/${font_path} ${font_file}
        EXPECTED_HASH SHA256=${font_hash} STATUS font_status)
      list(GET font_status 0 font_code)
      if(NOT font_code EQUAL 0)
        file(REMOVE ${font_file})
        message(WARNING "Could not download ${font_name}; the game will use its fallback font.")
      endif()
    endif()
  endforeach()

  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
  set(CUSTOMIZE_BUILD OFF CACHE BOOL "" FORCE)
  if(ANDROID)
    set(PLATFORM "Android" CACHE STRING "" FORCE)  # raylib's NativeActivity + OpenGL ES 2 backend
  elseif(GH_IOS)
    # SDL2, built here as a static library, gives raylib the window, the
    # touches, the keyboard and an OpenGL ES 2 context on UIKit.
    FetchContent_Declare(SDL2
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG release-2.30.9
      GIT_SHALLOW TRUE)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL2_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(SDL2)
    if(NOT TARGET SDL2::SDL2)
      add_library(SDL2::SDL2 ALIAS SDL2-static)
    endif()
    # raylib asks find_package for SDL2: it is the one just built.
    file(WRITE ${CMAKE_BINARY_DIR}/sdl2-built-here/SDL2Config.cmake "set(SDL2_FOUND TRUE)\n")
    set(SDL2_DIR ${CMAKE_BINARY_DIR}/sdl2-built-here CACHE PATH "" FORCE)
    set(PLATFORM "SDL" CACHE STRING "" FORCE)
    set(OPENGL_VERSION "ES 2.0" CACHE STRING "" FORCE)
  elseif(WIN32 AND GH_WINDOWS_LEGACY)
    set(OPENGL_VERSION "2.1" CACHE STRING "" FORCE)  # raylib's OpenGL 2.1 backend
  endif()
  # Pinned raylib release. Set FETCHCONTENT_SOURCE_DIR_RAYLIB to use a local copy.
  FetchContent_Declare(raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG 5.5
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(raylib)
  # src/audio_decode.cpp calls the decoders raylib compiles in (stb_vorbis,
  # dr_mp3, dr_wav): their headers are in raylib's external/ folder.
  if(EXISTS ${raylib_SOURCE_DIR}/src/external/dr_mp3.h)
    set(GH_RAYLIB_EXTERNAL ${raylib_SOURCE_DIR}/src/external)
  else()
    set(GH_RAYLIB_EXTERNAL ${raylib_SOURCE_DIR}/external)
  endif()
  set_source_files_properties(src/audio_decode.cpp src/audio_tracker.c PROPERTIES INCLUDE_DIRECTORIES ${GH_RAYLIB_EXTERNAL})
  # The main loop polls input ~1000 times per second and only renders at the
  # frame limit, so raylib must not swap/poll/sleep inside EndDrawing().
  target_compile_definitions(raylib PRIVATE SUPPORT_CUSTOM_FRAME_CONTROL=1)
  # FLAC (3.0.1, as R-Slice): raudio.c compiles dr_flac, which the game's own
  # decoder (src/audio_decode.cpp) uses for songs, and raylib for the rest.
  target_compile_definitions(raylib PRIVATE SUPPORT_FILEFORMAT_FLAC=1)
  # Options > Audio latency: raylib opens the audio device with miniaudio's
  # default buffer (10 ms x 3). Two variables added to raudio.c let the game
  # pick the size before InitAudioDevice(). Applied once, in raylib's source.
  set(gh_raudio ${raylib_SOURCE_DIR}/src/raudio.c)
  file(READ ${gh_raudio} gh_src)
  if(NOT gh_src MATCHES "GhAudioPeriodMs")
    set(gh_cb "    config.dataCallback = OnSendAudioDataToDevice;")
    set(gh_init "void InitAudioDevice(void)\n{")
    string(FIND "${gh_src}" "${gh_cb}" gh_at1)
    string(FIND "${gh_src}" "${gh_init}" gh_at2)
    if(gh_at1 EQUAL -1 OR gh_at2 EQUAL -1)
      message(FATAL_ERROR "Could not patch ${gh_raudio} (raylib 5.5 expected)")
    endif()
    string(REPLACE "${gh_cb}"
      "${gh_cb}\n    config.periodSizeInMilliseconds = GhAudioPeriodMs;  // God's Hand: Options > Audio latency\n    config.periods = GhAudioPeriods;"
      gh_src "${gh_src}")
    string(REPLACE "${gh_init}"
      "unsigned int GhAudioPeriodMs = 0, GhAudioPeriods = 0;  // God's Hand: the audio buffer (0: miniaudio's default)\n\n${gh_init}"
      gh_src "${gh_src}")
    file(WRITE ${gh_raudio} "${gh_src}")
    message(STATUS "Patched raylib's raudio.c: the game picks the audio buffer")
  endif()
  # Closing the audio device: raylib destroys the mixer's lock before the
  # device, while the sound card's callback may still take it; and miniaudio
  # 0.11 closes an AAudio stream without stopping it, which Android 11 and
  # older (AAudio over AudioTrack) cannot take: the callback thread runs into
  # the deleted stream and aborts the game as it quits ("Pure virtual function
  # called"). On Android the stream is stopped first and the callback thread
  # given time to leave (as Google's Oboe does); everywhere the lock goes last.
  file(READ ${gh_raudio} gh_src)
  if(NOT gh_src MATCHES "GhStopBeforeClose")
    set(gh_close "        ma_mutex_uninit(&AUDIO.System.lock);\n        ma_device_uninit(&AUDIO.System.device);")
    string(FIND "${gh_src}" "${gh_close}" gh_at)
    if(gh_at EQUAL -1)
      message(FATAL_ERROR "Could not patch CloseAudioDevice() in ${gh_raudio} (raylib 5.5 expected)")
    endif()
    string(REPLACE "${gh_close}"
      "        // GhStopBeforeClose (God's Hand): on Android stopped first; the lock last\n#if defined(__ANDROID__)\n        ma_device_stop(&AUDIO.System.device);\n        ma_sleep(20);  // Android 11 and older do not wait for a running callback\n#endif\n        ma_device_uninit(&AUDIO.System.device);\n        ma_mutex_uninit(&AUDIO.System.lock);"
      gh_src "${gh_src}")
    file(WRITE ${gh_raudio} "${gh_src}")
    message(STATUS "Patched raylib's raudio.c: the audio device stops before it closes")
  endif()
  # Voice chat (issue #206): the microphone opened on raylib's own miniaudio
  # context, so it is the same backend as the sound and no second audio
  # library comes in: GhCaptureStart/GhCaptureStop (cmake/raudio_capture.c.in)
  # added at the end of raudio.c, and the microphone closed first when the
  # audio device closes. Applied once, in raylib's own source.
  file(READ ${gh_raudio} gh_src)
  if(NOT gh_src MATCHES "GhCaptureStart")
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/cmake/raudio_capture.c.in gh_capture)
    set(gh_end "#endif      // SUPPORT_MODULE_RAUDIO")
    set(gh_close "        // GhStopBeforeClose (God's Hand): on Android stopped first; the lock last\n")
    set(gh_init "void InitAudioDevice(void)\n{")
    string(FIND "${gh_src}" "${gh_end}" gh_at1)
    string(FIND "${gh_src}" "${gh_close}" gh_at2)
    string(FIND "${gh_src}" "${gh_init}" gh_at3)
    if(gh_at1 EQUAL -1 OR gh_at2 EQUAL -1 OR gh_at3 EQUAL -1)
      message(FATAL_ERROR "Could not patch ${gh_raudio} for the microphone (raylib 5.5 expected)")
    endif()
    string(REPLACE "${gh_end}" "${gh_capture}${gh_end}" gh_src "${gh_src}")
    string(REPLACE "${gh_close}" "        GhCaptureStop();  // GhCaptureStart (Pulseforge Rewrite): the microphone closes first\n${gh_close}" gh_src "${gh_src}")
    string(REPLACE "${gh_init}" "void GhCaptureStop(void);\n\n${gh_init}" gh_src "${gh_src}")
    file(WRITE ${gh_raudio} "${gh_src}")
    message(STATUS "Patched raylib's raudio.c: voice chat's microphone")
  endif()
  # Textures clamp at their edges instead of repeating (raylib's default):
  # drawn with smoothing, a picture's edge otherwise picks up the colours of
  # its opposite edge - a thin line of the wrong colour along the left and
  # right sides of note atlases and of the camera layers (issue #36, seen on
  # phones, where the scale makes it show). Nothing in the game tiles a
  # texture by repeating it. Applied once, in raylib's own source.
  set(gh_rlgl ${raylib_SOURCE_DIR}/src/rlgl.h)
  file(READ ${gh_rlgl} gh_src)
  if(NOT gh_src MATCHES "GhClampByDefault")
    set(gh_wrap_s "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);       // Set texture to repeat on x-axis")
    set(gh_wrap_t "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);       // Set texture to repeat on y-axis")
    string(FIND "${gh_src}" "${gh_wrap_s}" gh_at1)
    string(FIND "${gh_src}" "${gh_wrap_t}" gh_at2)
    if(gh_at1 EQUAL -1 OR gh_at2 EQUAL -1)
      message(FATAL_ERROR "Could not patch ${gh_rlgl} (raylib 5.5 expected)")
    endif()
    string(REPLACE "${gh_wrap_s}" "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);  // GhClampByDefault (God's Hand)" gh_src "${gh_src}")
    string(REPLACE "${gh_wrap_t}" "glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);  // GhClampByDefault (God's Hand)" gh_src "${gh_src}")
    string(REGEX MATCHALL "GhClampByDefault" gh_found "${gh_src}")
    list(LENGTH gh_found gh_count)
    if(NOT gh_count EQUAL 4)  # both branches of rlLoadTexture, S and T
      message(FATAL_ERROR "Could not patch ${gh_rlgl}: ${gh_count} of 4 places (raylib 5.5 expected)")
    endif()
    file(WRITE ${gh_rlgl} "${gh_src}")
    message(STATUS "Patched raylib's rlgl.h: textures clamp at their edges")
  endif()
  # OpenGL ES (phones and tablets): the draw batch's buffers are orphaned
  # before each upload (issue #136). Every time the pictures so far go to
  # the graphics card (a change of shader, blend mode or target, tens of
  # times a frame), raylib writes the next ones over the buffer the card has
  # still to draw from; phones' graphics, which draw the whole frame at its
  # end, then copy that buffer whole each time, or wait. Given fresh storage
  # they do neither (the usual way to stream vertices on them). Desktop
  # drivers keep raylib's way (Mesa's software one is slower orphaning).
  # Applied once, in raylib's own source.
  file(READ ${gh_rlgl} gh_src)
  if(NOT gh_src MATCHES "GhOrphanBatch")
    set(gh_orphaned 0)
    foreach(gh_part "vertices|3*sizeof(float)" "texcoords|2*sizeof(float)" "normals|3*sizeof(float)" "colors|4*sizeof(unsigned char)")
      string(REPLACE "|" ";" gh_pp "${gh_part}")
      list(GET gh_pp 0 gh_arr)
      list(GET gh_pp 1 gh_size)
      set(gh_upload "glBufferSubData(GL_ARRAY_BUFFER, 0, RLGL.State.vertexCounter*${gh_size}, batch->vertexBuffer[batch->currentBuffer].${gh_arr});")
      string(FIND "${gh_src}" "${gh_upload}" gh_at)
      if(NOT gh_at EQUAL -1)
        string(REPLACE "${gh_upload}"
          "#if defined(GRAPHICS_API_OPENGL_ES2)\n        glBufferData(GL_ARRAY_BUFFER, batch->vertexBuffer[batch->currentBuffer].elementCount*4*${gh_size}, NULL, GL_DYNAMIC_DRAW);  // GhOrphanBatch (God's Hand)\n#endif\n        ${gh_upload}"
          gh_src "${gh_src}")
        math(EXPR gh_orphaned "${gh_orphaned} + 1")
      endif()
    endforeach()
    if(NOT gh_orphaned EQUAL 4)
      message(FATAL_ERROR "Could not patch ${gh_rlgl}: ${gh_orphaned} of 4 uploads (raylib 5.5 expected)")
    endif()
    file(WRITE ${gh_rlgl} "${gh_src}")
    message(STATUS "Patched raylib's rlgl.h: the draw batch's buffers are orphaned before each upload")
  endif()
  # Older drivers (issue #213): raylib's OpenGL 3.3 code on the 3.0 to 3.2
  # contexts they give (Intel HD Graphics 2000 and 3000: 3.1), asked for
  # when 3.3 is not there - GLSL 330 compiled as the context's GLSL, grey
  # pictures as RGBA without swizzles (cmake/rlgl_gl30_*.c.in) - and a
  # window that cannot be made said, not a crash (rcore_glfw_fallback.c.in).
  # Nothing changes where OpenGL 3.3 is. Applied once, in raylib's own source.
  file(READ ${gh_rlgl} gh_src)
  if(NOT gh_src MATCHES "GhGl30Fallback")
    file(READ ${CMAKE_SOURCE_DIR}/cmake/rlgl_gl30_fallback.c.in gh_fn)
    file(READ ${CMAKE_SOURCE_DIR}/cmake/rlgl_gl30_load.c.in gh_on_load)
    file(READ ${CMAKE_SOURCE_DIR}/cmake/rlgl_gl30_update.c.in gh_on_update)
    file(READ ${CMAKE_SOURCE_DIR}/cmake/rlgl_gl30_source.c.in gh_on_source)
    set(gh_load "unsigned int rlLoadTexture(const void *data, int width, int height, int format, int mipmapCount)\n{\n    unsigned int id = 0;\n")
    set(gh_update "void rlUpdateTexture(unsigned int id, int offsetX, int offsetY, int width, int height, int format, const void *data)\n{\n")
    set(gh_source "    glShaderSource(shader, 1, &shaderCode, NULL);\n")
    foreach(gh_anchor IN ITEMS "${gh_load}" "${gh_update}" "${gh_source}")
      string(FIND "${gh_src}" "${gh_anchor}" gh_at)
      if(gh_at EQUAL -1)
        message(FATAL_ERROR "Could not patch ${gh_rlgl} for OpenGL 3.0 to 3.2 (raylib 5.5 expected)")
      endif()
    endforeach()
    string(REPLACE "${gh_load}" "${gh_fn}${gh_load}${gh_on_load}" gh_src "${gh_src}")
    string(REPLACE "${gh_update}" "${gh_update}${gh_on_update}" gh_src "${gh_src}")
    string(REPLACE "${gh_source}" "${gh_on_source}" gh_src "${gh_src}")
    string(REGEX MATCHALL "// GhGl30Fallback" gh_found "${gh_src}")
    list(LENGTH gh_found gh_count)
    if(NOT gh_count EQUAL 4)  # the helpers, rlLoadTexture, rlUpdateTexture, rlCompileShader
      message(FATAL_ERROR "Could not patch ${gh_rlgl}: ${gh_count} of 4 places for OpenGL 3.0 to 3.2 (raylib 5.5 expected)")
    endif()
    file(WRITE ${gh_rlgl} "${gh_src}")
    message(STATUS "Patched raylib's rlgl.h: OpenGL 3.0 to 3.2 contexts")
  endif()
  set(gh_glfw ${raylib_SOURCE_DIR}/src/platforms/rcore_desktop_glfw.c)
  if(EXISTS ${gh_glfw})
    file(READ ${gh_glfw} gh_src)
    if(NOT gh_src MATCHES "GhGl30Fallback")
      file(READ ${CMAKE_SOURCE_DIR}/cmake/rcore_glfw_fallback.c.in gh_fn)
      set(gh_create "        platform.handle = glfwCreateWindow(creationWidth, creationHeight, (CORE.Window.title != 0)? CORE.Window.title : \" \", NULL, NULL);\n")
      string(FIND "${gh_src}" "${gh_create}" gh_at)
      if(gh_at EQUAL -1)
        message(FATAL_ERROR "Could not patch ${gh_glfw} (raylib 5.5 expected)")
      endif()
      string(REPLACE "${gh_create}" "${gh_create}${gh_fn}" gh_src "${gh_src}")
      file(WRITE ${gh_glfw} "${gh_src}")
      message(STATUS "Patched raylib's rcore_desktop_glfw.c: OpenGL 3.0 to 3.2 contexts, no crash without a window")
    endif()
  endif()
  # raylib 5.5's InitWindow goes on to OpenGL when the platform could not
  # start (no window, no context), and crashes there: it stops instead, and
  # IsWindowReady() says so.
  set(gh_rcore ${raylib_SOURCE_DIR}/src/rcore.c)
  file(READ ${gh_rcore} gh_src)
  if(NOT gh_src MATCHES "GhGl30Fallback")
    set(gh_init "    InitPlatform();\n")
    string(FIND "${gh_src}" "${gh_init}" gh_at)
    if(gh_at EQUAL -1)
      message(FATAL_ERROR "Could not patch ${gh_rcore} (raylib 5.5 expected)")
    endif()
    string(REPLACE "${gh_init}" "    if (InitPlatform() != 0)  // GhGl30Fallback (Pulseforge Rewrite, issue #213)\n    {\n        TRACELOG(LOG_WARNING, \"SYSTEM: Failed to initialize Platform\");\n        return;\n    }\n" gh_src "${gh_src}")
    file(WRITE ${gh_rcore} "${gh_src}")
    message(STATUS "Patched raylib's rcore.c: no OpenGL calls without a window")
  endif()
  if(ANDROID)
    # Android: make raylib follow the window when it changes size (see
    # cmake/raylib_android_resize.c). Applied once, in raylib's own source.
    set(gh_rcore ${raylib_SOURCE_DIR}/src/platforms/rcore_android.c)
    file(READ ${gh_rcore} gh_src)
    if(NOT gh_src MATCHES "GhFollowWindowSize")
      file(READ ${CMAKE_SOURCE_DIR}/cmake/raylib_android_resize.c gh_fn)
      set(gh_def "static void AndroidCommandCallback(struct android_app *app, int32_t cmd)\n{")
      string(REPLACE "${gh_def}" "${gh_fn}${gh_def}" gh_src "${gh_src}")
      string(REPLACE "        case APP_CMD_CONFIG_CHANGED:"
        "        case APP_CMD_WINDOW_RESIZED:\n        case APP_CMD_CONTENT_RECT_CHANGED:\n        case APP_CMD_CONFIG_CHANGED:"
        gh_src "${gh_src}")
      string(REPLACE "            // Check screen orientation here!" "            GhFollowWindowSize(app);" gh_src "${gh_src}")
      string(REPLACE "platform.contextRebindRequired = false;"
        "platform.contextRebindRequired = false;\n                    GhFollowWindowSize(app);" gh_src "${gh_src}")
      string(REGEX MATCHALL "GhFollowWindowSize\\(app\\)" gh_calls "${gh_src}")
      list(LENGTH gh_calls gh_count)
      if(NOT gh_count EQUAL 2 OR NOT gh_src MATCHES "case APP_CMD_WINDOW_RESIZED")
        message(FATAL_ERROR "Could not patch ${gh_rcore} (raylib 5.5 expected)")
      endif()
      file(WRITE ${gh_rcore} "${gh_src}")
      message(STATUS "Patched raylib's rcore_android.c to follow window size changes")
    endif()
    # Android (2.9.2): raylib's PollInputEvents waits for the next event while
    # the game is in the background (ALooper_pollOnce(-1)), and kept waiting
    # once the activity was being destroyed - the game's thread then never
    # saw WindowShouldClose(), and Android's thread waited for it for ever
    # (the game hung on closing, a black screen the next time). It returns at
    # once now. Applied once, in raylib's own source.
    file(READ ${gh_rcore} gh_src)
    if(NOT gh_src MATCHES "GhNoWaitAfterDestroy")
      set(gh_destroy "        if (platform.app->destroyRequested != 0)\n        {\n            CORE.Window.shouldClose = true;\n        }\n    }\n}")
      string(FIND "${gh_src}" "${gh_destroy}" gh_at)
      if(gh_at EQUAL -1)
        message(FATAL_ERROR "Could not patch PollInputEvents() in ${gh_rcore} (raylib 5.5 expected)")
      endif()
      string(REPLACE "${gh_destroy}"
        "        if (platform.app->destroyRequested != 0)\n        {\n            CORE.Window.shouldClose = true;\n            break;  // GhNoWaitAfterDestroy (God's Hand): no waiting for more events once closing\n        }\n    }\n}"
        gh_src "${gh_src}")
      file(WRITE ${gh_rcore} "${gh_src}")
      message(STATUS "Patched raylib's rcore_android.c to stop waiting for events once the activity closes")
    endif()
  endif()

  if(GH_IOS)
    # iOS: the window is the whole screen, whatever size raylib asks for, and
    # raylib works in its pixels (the drawable's). Applied once, in raylib's own source.
    set(gh_sdl ${raylib_SOURCE_DIR}/src/platforms/rcore_desktop_sdl.c)
    file(READ ${gh_sdl} gh_src)
    if(NOT gh_src MATCHES "GhIosScreenPixels")
      string(REPLACE "        CORE.Window.ready = true;\n"
        "        CORE.Window.ready = true;\n#if defined(__IPHONEOS__)\n        {   // GhIosScreenPixels (God's Hand): the screen, in pixels\n            int gw = 0, gh = 0;\n            SDL_GL_GetDrawableSize(platform.window, &gw, &gh);\n            if ((gw > 0) && (gh > 0)) { CORE.Window.screen.width = gw; CORE.Window.screen.height = gh; }\n        }\n#endif\n"
        gh_src "${gh_src}")
      string(REPLACE "                        const int width = event.window.data1;\n                        const int height = event.window.data2;\n"
        "                        int width = event.window.data1;\n                        int height = event.window.data2;\n#if defined(__IPHONEOS__)\n                        SDL_GL_GetDrawableSize(platform.window, &width, &height);  // GhIosScreenPixels\n#endif\n"
        gh_src "${gh_src}")
      string(REGEX MATCHALL "GhIosScreenPixels" gh_marks "${gh_src}")
      list(LENGTH gh_marks gh_count)
      if(NOT gh_count EQUAL 2)
        message(FATAL_ERROR "Could not patch ${gh_sdl} (raylib 5.5 expected)")
      endif()
      file(WRITE ${gh_sdl} "${gh_src}")
      message(STATUS "Patched raylib's rcore_desktop_sdl.c: the iOS screen in pixels")
    endif()
    # GetWindowScaleDPI() on SDL2 is always 1 and says so on every call (raylib
    # calls it for scissors and textures with high DPI on): iOS's screen is in
    # pixels here, so 1 is right and the warning goes.
    set(gh_sdl ${raylib_SOURCE_DIR}/src/platforms/rcore_desktop_sdl.c)
    file(READ ${gh_sdl} gh_src)
    if(NOT gh_src MATCHES "GhIosDpiScale")
      set(gh_dpi_warn "    TRACELOG(LOG_WARNING, \"GetWindowScaleDPI() not implemented on target platform\");")
      string(FIND "${gh_src}" "${gh_dpi_warn}" gh_at)
      if(gh_at EQUAL -1)
        message(FATAL_ERROR "Could not patch ${gh_sdl}: no GetWindowScaleDPI warning (raylib 5.5 expected)")
      endif()
      string(REPLACE "${gh_dpi_warn}" "    // GhIosDpiScale (God's Hand): iOS's screen is in pixels here, so 1 is right" gh_src "${gh_src}")
      file(WRITE ${gh_sdl} "${gh_src}")
      message(STATUS "Patched raylib's rcore_desktop_sdl.c: no DPI warning on iOS")
    endif()
    # iOS has no framebuffer 0: SDL draws the screen into a framebuffer of its
    # own (SDL_SysWMinfo.info.uikit.framebuffer), which "must be bound when
    # rendering to the screen". rlgl binds 0 after a render texture (the
    # game's canvas, every frame), so there it binds SDL's instead; the
    # platform layer sets which one once the window is open.
    set(gh_rlgl ${raylib_SOURCE_DIR}/src/rlgl.h)
    file(READ ${gh_rlgl} gh_src)
    if(NOT gh_src MATCHES "GhIosDefaultFramebuffer")
      string(REGEX MATCHALL "glBindFramebuffer\\(GL_FRAMEBUFFER, 0\\)" gh_zero "${gh_src}")
      list(LENGTH gh_zero gh_zeros)
      string(REPLACE "glBindFramebuffer(GL_FRAMEBUFFER, 0)" "glBindFramebuffer(GL_FRAMEBUFFER, GhIosDefaultFramebuffer)" gh_src "${gh_src}")
      string(REPLACE "#if defined(RLGL_IMPLEMENTATION)\n"
        "#if defined(RLGL_IMPLEMENTATION)\n// God's Hand (iOS): SDL's framebuffer stands for framebuffer 0, which iOS does not have.\nunsigned int GhIosDefaultFramebuffer = 0;\n"
        gh_src "${gh_src}")
      string(REGEX MATCHALL "unsigned int GhIosDefaultFramebuffer = 0" gh_defs "${gh_src}")  # no ";": it would split the list
      list(LENGTH gh_defs gh_count)
      if(gh_zeros LESS 1 OR NOT gh_count EQUAL 1)
        message(FATAL_ERROR "Could not patch ${gh_rlgl} (raylib 5.5 expected)")
      endif()
      file(WRITE ${gh_rlgl} "${gh_src}")
      message(STATUS "Patched raylib's rlgl.h: SDL's framebuffer for the screen (${gh_zeros} places)")
    endif()
    # miniaudio's iOS audio session is Objective-C: raudio.c is compiled as such.
    set_source_files_properties(${raylib_SOURCE_DIR}/src/raudio.c TARGET_DIRECTORY raylib PROPERTIES LANGUAGE OBJC)
  endif()

  set(GH_GAME_SOURCES
    src/main.cpp
    src/app.cpp
    src/app_icon.cpp
    src/audio.cpp
    src/audio_decode.cpp
    src/audio_tracker.c
    src/system_media.cpp
    src/input.cpp
    src/settings.cpp
    src/library.cpp
    src/gfx.cpp
    src/characters.cpp
    src/stage.cpp
    src/states_menu.cpp
    src/modifiers_panel.cpp
    src/line_edit.cpp
    src/system_ui.cpp
    src/startup_guard.cpp
    src/song_icons.cpp
    src/psych_menus.cpp
    src/pulseforge_ui.cpp
    src/states_options.cpp
    src/state_play.cpp
    src/play_psych.cpp
    src/play_splash.cpp
    src/scene_draw.cpp
    src/video.cpp
    src/media_player.cpp
    src/view3d.cpp
    src/state_results.cpp
    src/state_editor.cpp
    src/state_editors.cpp
    src/state_modpacks.cpp
    src/state_mods.cpp
    src/state_characters.cpp
    src/cast_export.cpp
    src/state_json_merge.cpp
    src/state_autochart.cpp
    src/state_sniff.cpp
    src/autochart_train.cpp
    src/process.cpp
    src/net.cpp
    src/updater_job.cpp
    src/forge_fetch.cpp
    src/render_mode.cpp
    src/platform.cpp
    src/folder_picker.cpp
    src/psych_ui.cpp
    src/dialogue_box.cpp
    src/note_renderer.cpp
    src/sysinfo.cpp
    src/touch_ui.cpp
    src/visualizer.cpp
    src/check_scripts.cpp
    src/performance.cpp
    src/voice.cpp
    src/state_multiplayer.cpp
  )
  if(ANDROID)
    # NativeActivity loads libgodshand.so; raylib's android_main() calls main().
    add_library(godshand SHARED ${GH_GAME_SOURCES})
    target_include_directories(godshand PRIVATE ${ANDROID_NDK}/sources/android/native_app_glue)
    target_link_libraries(godshand PRIVATE gh_core raylib android log EGL GLESv2 OpenSLES mediandk m)
    target_link_options(godshand PRIVATE -u ANativeActivity_onCreate -Wl,--no-undefined -Wl,-z,max-page-size=16384)
  elseif(GH_IOS)
    # The app bundle: SDL2main starts UIKit and calls the game's main (SDL_main).
    set(GH_IOS_ICONS ${CMAKE_SOURCE_DIR}/ios/icons/AppIcon60x60@2x.png ${CMAKE_SOURCE_DIR}/ios/icons/AppIcon60x60@3x.png
                     ${CMAKE_SOURCE_DIR}/ios/icons/AppIcon76x76@2x~ipad.png ${CMAKE_SOURCE_DIR}/ios/icons/AppIcon83.5x83.5@2x~ipad.png)
    add_executable(godshand MACOSX_BUNDLE ${GH_GAME_SOURCES} src/platform_ios.mm)
    set_source_files_properties(src/platform_ios.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
      set(GH_IOS_PLATFORM "iPhoneSimulator")
    else()
      set(GH_IOS_PLATFORM "iPhoneOS")
    endif()
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
      set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0)
    endif()
    configure_file(${CMAKE_SOURCE_DIR}/ios/Info.plist.in ${CMAKE_BINARY_DIR}/ios-Info.plist @ONLY)
    set_target_properties(godshand PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST ${CMAKE_BINARY_DIR}/ios-Info.plist
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "io.github.deatuamae67.godshand"
      XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
      XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
      XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO"
      XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "")
    target_link_libraries(godshand PRIVATE SDL2::SDL2main SDL2::SDL2
      "-framework Foundation" "-framework UIKit" "-framework OpenGLES" "-framework QuartzCore" "-framework CoreGraphics"
      "-framework AVFoundation" "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreMotion" "-framework GameController"
      "-framework CoreHaptics" "-framework Metal" "-framework UniformTypeIdentifiers")
  else()
    add_executable(godshand WIN32 ${GH_GAME_SOURCES})
  endif()
  if(WIN32)
    # The manifest: the Windows versions the game is made for (Vista on), and
    # UTF-8 as the process code page (Windows 10 1903+): files and folders
    # named in any script (mods with Chinese, Japanese... names) open.
    # The program's icon (Explorer, the taskbar and the window: GLFW gives the
    # window the GLFW_ICON resource). One resource script, written with full
    # paths that both windres and rc.exe find from the build folder; MinGW
    # takes the manifest in it too (one .rsrc section), MSVC directly.
    set(GH_MANIFEST "${CMAKE_SOURCE_DIR}/src/windows/godshand.manifest")
    set(GH_ICON "${CMAKE_SOURCE_DIR}/src/windows/godshand.ico")
    set(GH_RC_TEXT "GLFW_ICON ICON \"${GH_ICON}\"\n")
    if(MSVC)
      target_sources(godshand PRIVATE src/windows/godshand.manifest)
    else()
      string(PREPEND GH_RC_TEXT "1 24 \"${GH_MANIFEST}\"\n")
    endif()
    set(GH_WIN_RC "${CMAKE_BINARY_DIR}/godshand_win.rc")
    file(CONFIGURE OUTPUT "${GH_WIN_RC}" CONTENT "${GH_RC_TEXT}")
    target_sources(godshand PRIVATE "${GH_WIN_RC}")
    set_source_files_properties("${GH_WIN_RC}" PROPERTIES OBJECT_DEPENDS "${GH_ICON};${GH_MANIFEST}")
    if(GH_WINDOWS_LEGACY)
      # Only what Windows Vista has, and a program Vista and later accept.
      target_compile_definitions(gh_core PUBLIC _WIN32_WINNT=0x0600 WINVER=0x0600 GH_WINDOWS_LEGACY=1)  # the game's too, through gh_core
      target_compile_definitions(raylib PRIVATE _WIN32_WINNT=0x0600 WINVER=0x0600)
      if(MSVC)
        target_link_options(godshand PRIVATE /SUBSYSTEM:WINDOWS,6.0)
      else()
        target_link_options(godshand PRIVATE -Wl,--subsystem,windows:6.0 -Wl,--major-os-version,6 -Wl,--minor-os-version,0)
      endif()
    elseif(GH_WINDOWS_7)
      # Only what Windows 7 has, and a program 7 and later accept.
      target_compile_definitions(gh_core PUBLIC _WIN32_WINNT=0x0601 WINVER=0x0601 GH_WINDOWS_7=1)
      target_compile_definitions(raylib PRIVATE _WIN32_WINNT=0x0601 WINVER=0x0601)
      if(MSVC)
        target_link_options(godshand PRIVATE /SUBSYSTEM:WINDOWS,6.01)
      else()
        target_link_options(godshand PRIVATE -Wl,--subsystem,windows:6.1 -Wl,--major-os-version,6 -Wl,--minor-os-version,1)
      endif()
    endif()
  endif()
  target_link_libraries(godshand PRIVATE gh_core raylib)
  if(GH_GHX_FULL)
    target_sources(godshand PRIVATE src/state_ghx_editor.cpp)  # the GHX chart editor, in every build
  endif()
  if(GH_ENABLE_GHX AND NOT ANDROID AND NOT GH_IOS)
    add_executable(ghx-graphical-play tools/ghx_graphical_main.cpp)
    target_link_libraries(ghx-graphical-play PRIVATE gh_core raylib)
  endif()
  target_compile_definitions(godshand PRIVATE GH_VERSION="${PROJECT_VERSION}")
  target_include_directories(godshand PRIVATE ${pl_mpeg_SOURCE_DIR})
  if(MSVC)
    target_compile_options(godshand PRIVATE /W3 /utf-8)
    target_link_options(godshand PRIVATE /ENTRY:mainCRTStartup)
  else()
    target_compile_options(godshand PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  endif()
  if(MINGW)
    target_link_options(godshand PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
  if(APPLE AND NOT GH_IOS)
    target_link_libraries(godshand PRIVATE "-framework IOKit" "-framework Cocoa" "-framework OpenGL" "-framework CoreFoundation")
    # A game for macOS (Game Mode): the Info.plist inside the program itself.
    target_link_options(godshand PRIVATE "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_SOURCE_DIR}/cmake/Info.plist")
  endif()
  if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(godshand PRIVATE ${CMAKE_DL_LIBS})  # the FPS counter asks NVIDIA's library, when there is one
  endif()
  if(WIN32)
    target_link_libraries(godshand PRIVATE shell32 ole32 comdlg32 opengl32 advapi32 urlmon wininet)  # the folder and file dialogs; the processor's name (psapi and pdh are looked up); downloads without curl
  endif()

  # iOS: the game's files inside the app; copied into Documents at the first start.
  if(GH_IOS)
    add_custom_command(TARGET godshand POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets $<TARGET_BUNDLE_CONTENT_DIR:godshand>/assets
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/songs $<TARGET_BUNDLE_CONTENT_DIR:godshand>/songs
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/licenses $<TARGET_BUNDLE_CONTENT_DIR:godshand>/licenses
      COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE $<TARGET_BUNDLE_CONTENT_DIR:godshand>/LICENSE
      COMMAND ${CMAKE_COMMAND} -E copy ${GH_IOS_ICONS} $<TARGET_BUNDLE_CONTENT_DIR:godshand>/)
  endif()

  # Runtime layout next to the executable: assets/, songs/, mods/
  if(NOT ANDROID AND NOT GH_IOS)
    add_custom_command(TARGET godshand POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:godshand>/assets
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/songs $<TARGET_FILE_DIR:godshand>/songs
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:godshand>/mods)

    # The game's own files (the release packages: cmake --install --component game);
    # raylib's library and headers for programmers stay out.
    install(TARGETS godshand RUNTIME DESTINATION . COMPONENT game)
    install(DIRECTORY assets songs DESTINATION . COMPONENT game)
    install(FILES README.md LICENSE tools/ghx_explicit.py tools/ghx_wr_stream.py DESTINATION . COMPONENT game)
    install(DIRECTORY licenses DESTINATION . COMPONENT game)  # third-party license texts (Apache 2.0)
  endif()
endif()

# Streamed song audio is tested with raylib's decoders when raylib is built.
if(GH_BUILD_TESTS AND TARGET raylib)
  target_sources(gh_tests PRIVATE tests/audio_tests.cpp src/audio.cpp src/audio_decode.cpp src/audio_tracker.c src/system_media.cpp src/platform.cpp src/folder_picker.cpp
                 src/render_mode.cpp src/process.cpp src/net.cpp src/updater_job.cpp src/forge_fetch.cpp src/sysinfo.cpp src/settings.cpp
                 src/autochart_train.cpp)
  target_link_libraries(gh_tests PRIVATE raylib)
  if(WIN32)
    target_link_libraries(gh_tests PRIVATE shell32 ole32 comdlg32 advapi32 urlmon wininet)  # platform.cpp's folder and file dialogs; sysinfo.cpp's registry reads; net.cpp
  endif()
  if(APPLE)
    target_link_libraries(gh_tests PRIVATE "-framework Cocoa" "-framework IOKit" "-framework CoreFoundation")  # sysinfo.cpp
  endif()
  target_compile_definitions(gh_tests PRIVATE GH_AUDIO_TESTS=1)
endif()

# Link-time optimisation (-DGH_LTO=ON): the game's code and its libraries'
# optimised as one program (calls across files inlined), in builds for
# playing (Release, RelWithDebInfo, MinSizeRel) where the compiler can. Off
# by default: measured on GCC 13 it made a smaller game (15.6 MB, not 17.9)
# but no faster one - chart loads and gameplay the same within their noise,
# their time in zstd, SHA-256 and the graphics driver - and links far slower.
option(GH_LTO "Link-time optimisation of the game in release builds" OFF)
if(GH_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT GH_IPO_OK OUTPUT GH_IPO_WHY LANGUAGES C CXX)
  if(GH_IPO_OK)
    foreach(t IN ITEMS gh_core gh_lua gh_miniz gh_7z gh_zstd raylib godshand gh_tests)
      if(TARGET ${t})
        foreach(cfg IN ITEMS RELEASE RELWITHDEBINFO MINSIZEREL)
          set_property(TARGET ${t} PROPERTY INTERPROCEDURAL_OPTIMIZATION_${cfg} ON)
        endforeach()
      endif()
    endforeach()
    message(STATUS "Link-time optimisation: on")
  else()
    message(STATUS "Link-time optimisation: not with this compiler (${GH_IPO_WHY})")
  endif()
endif()

# Bundled GXT2 playback. An explicit checkout overrides the bundled headers.
set(GH_GXT_INTEROP_DIR "" CACHE PATH "GHX checkout interop directory for experimental .gxt.ghx playback")
if(GH_GXT_INTEROP_DIR)
  find_package(ZLIB 1.2.9 REQUIRED)
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
  target_include_directories(gh_core PRIVATE "${GH_GXT_INTEROP_DIR}")
  target_compile_definitions(gh_core PRIVATE GH_GXT_TRIAL=1)
  target_link_libraries(gh_core PRIVATE OpenSSL::Crypto ZLIB::ZLIB)
  set(GXT_LIBS OpenSSL::Crypto ZLIB::ZLIB)
else()
  set(GH_GXT_INTEROP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/gxt")
  set(GXT_LIBS gh_miniz)
  target_include_directories(gh_core PRIVATE "${GH_GXT_INTEROP_DIR}")
  target_compile_definitions(gh_core PRIVATE GH_GXT_TRIAL=1)
endif()
if(GH_BUILD_TESTS)
  add_executable(gxt-resident-test tests/gxt_resident.cpp)
  target_include_directories(gxt-resident-test PRIVATE "${GH_GXT_INTEROP_DIR}")
  target_link_libraries(gxt-resident-test PRIVATE gh_core ${GXT_LIBS})
  add_test(NAME gxt_resident COMMAND gxt-resident-test)
endif()

if(NOT CMAKE_CROSSCOMPILING AND NOT ANDROID AND NOT IOS)
  add_executable(ghx-v4-stream EXCLUDE_FROM_ALL tools/ghx_v4_stream.cpp)
  target_link_libraries(ghx-v4-stream PRIVATE gh_core)
endif()
