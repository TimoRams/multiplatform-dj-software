cmake_minimum_required(VERSION 3.25)

set(PROJECT_NAME "BrockDJ")
option(BROCKDJ_ENABLE_STEMS "Build real-time stem separation" ON)
option(BROCKDJ_ENABLE_BEAT_THIS "Build native neural beat analysis" ON)
option(BROCKDJ_ENABLE_LINKSEG "Build native LinkSeg song section analysis" ON)
if(APPLE)
    set(_brockdj_macos_minimum "13.0")
    if(BROCKDJ_ENABLE_STEMS OR BROCKDJ_ENABLE_BEAT_THIS OR BROCKDJ_ENABLE_LINKSEG)
        set(_brockdj_macos_arch "${CMAKE_OSX_ARCHITECTURES}")
        if(NOT _brockdj_macos_arch)
            # CMake determines CMAKE_HOST_SYSTEM_PROCESSOR during project().
            execute_process(COMMAND /usr/bin/uname -m OUTPUT_VARIABLE _brockdj_macos_arch
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        endif()
        if(_brockdj_macos_arch STREQUAL "x86_64")
            set(_brockdj_macos_minimum "13.4")
        else()
            set(_brockdj_macos_minimum "14.0")
        endif()
    endif()
    # Older build trees cached BrockDJ's former default before ONNX was enabled.
    get_property(_brockdj_target_help CACHE CMAKE_OSX_DEPLOYMENT_TARGET PROPERTY HELPSTRING)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET OR
            (_brockdj_target_help STREQUAL "Minimum supported macOS version" AND
             CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS _brockdj_macos_minimum))
        message(STATUS "Setting macOS deployment target to ${_brockdj_macos_minimum}")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "${_brockdj_macos_minimum}" CACHE STRING
            "Minimum supported macOS version" FORCE)
    endif()
endif()
project(${PROJECT_NAME} VERSION 0.0.1 LANGUAGES C CXX)
set(BROCKDJ_PROJECT_VERSION "${PROJECT_VERSION}" CACHE STRING "BrockDJ project version" FORCE)

# A plain `cmake -B build` must produce an optimized, debuggable app: an
# unoptimized audio engine is not usable for DJing.
get_property(_brockdj_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _brockdj_multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CheckCXXSourceCompiles)
check_cxx_source_compiles("
    #include <expected>
    int main() {
        std::expected<int, int> result = 42;
        return result.value() == 42 ? 0 : 1;
    }" BROCKDJ_HAS_STD_EXPECTED)
if(NOT BROCKDJ_HAS_STD_EXPECTED)
    message(FATAL_ERROR
        "BrockDJ requires C++23 std::expected support in the compiler and "
        "standard library. On Linux use GCC 13 or newer, or a Clang toolchain "
        "with a compatible C++23 standard library.")
endif()

option(BROCKDJ_ENABLE_NATIVE_ARCH "Enable target-specific -march=native code generation for local release builds" OFF)
option(BROCKDJ_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer for non-shipping builds" OFF)
option(BROCKDJ_OPTIMIZE_DEBUG_ANALYSIS
    "Optimize analysis and realtime audio in Debug builds (disable for detailed debugging)" ON)
if(BROCKDJ_OPTIMIZE_DEBUG_ANALYSIS AND NOT MSVC
   AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    # JUCE's FFT implementation is part of its amalgamated DSP module.
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/analysis/internal/AnalysisOrchestrator.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/analysis/internal/BeatAnalysis.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/analysis/internal/ElectronicAnalysis.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/analysis/internal/FeatureAnalysis.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/waveform/internal/WaveformEnvelopePass.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs/JUCE/modules/juce_dsp/juce_dsp.cpp"
        APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Debug>:-Og>"
    )
    # Keylock, scratch resampling and stem mixing must meet audio deadlines even
    # in the local Debug build. Disable the option when stepping through them.
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/TimeStretchProcessor.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/waveform/render/WaveformTileRasterizer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/cache/CachedPlaybackAudioSource.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/RenderModeRouter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/internal/ScratchResampler.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/StemSeparationService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/StemInference.cpp"
        APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>"
    )
endif()
if(BROCKDJ_ENABLE_SANITIZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" OR WIN32)
        message(FATAL_ERROR "BROCKDJ_ENABLE_SANITIZERS requires a Unix GCC or Clang toolchain")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()
unset(RDBJ_ENABLE_NATIVE_SIMD CACHE)
option(RDBJ_ENABLE_QML_CACHEGEN "Compile QML to C++ cache files. Disable for faster local dev builds." ON)

# Ensure Qt can be found when installed via pacman (Linux only)
if(UNIX AND NOT APPLE)
    list(APPEND CMAKE_PREFIX_PATH "/usr/lib/cmake" "/usr/local/lib/cmake")
endif()

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM AND NOT MSVC)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    message(STATUS "Using ccache compiler launcher for faster rebuilds")
endif()

# Qt setup
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Sql Concurrent ShaderTools Network)
if(UNIX AND NOT APPLE)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()
find_package(Qt6 QUIET COMPONENTS Bluetooth)
find_package(Threads REQUIRED)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
    qt_policy(SET QTP0001 NEW)
endif()
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8)
    qt_policy(SET QTP0004 NEW)
endif()
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
include(ProcessorCount)
ProcessorCount(_cpu_count)
set(BROCKDJ_AUTOGEN_PARALLEL "4" CACHE STRING
    "Maximum parallel Qt autogen (moc/uic/rcc) jobs; 0 uses all available CPUs")
if(BROCKDJ_AUTOGEN_PARALLEL EQUAL 0)
    set(CMAKE_AUTOGEN_PARALLEL ${_cpu_count})
elseif(BROCKDJ_AUTOGEN_PARALLEL GREATER 0)
    # Qt autogen is memory-heavy. Keeping it below the compile-job count makes
    # incremental builds much more responsive on typical development machines.
    set(CMAKE_AUTOGEN_PARALLEL ${BROCKDJ_AUTOGEN_PARALLEL})
endif()

function(_rdbj_define_imported_binary_target target_name include_dir library_path)
    if(NOT TARGET ${target_name})
        add_library(${target_name} UNKNOWN IMPORTED)
        set_target_properties(${target_name} PROPERTIES
            IMPORTED_LOCATION "${library_path}"
            INTERFACE_INCLUDE_DIRECTORIES "${include_dir}")
    endif()
endfunction()

# Third-party dependencies (cross-platform)
find_package(PkgConfig QUIET)

if(UNIX AND NOT APPLE)
    pkg_check_modules(JACK QUIET IMPORTED_TARGET jack)
    if(TARGET PkgConfig::JACK)
        message(STATUS "Enabling JUCE JACK backend")
        add_compile_definitions(JUCE_JACK=1)
    endif()

    pkg_check_modules(LIBUSB QUIET IMPORTED_TARGET libusb-1.0)
    if(TARGET PkgConfig::LIBUSB)
        message(STATUS "Enabling Linux controller HID support via libusb")
        add_compile_definitions(BROCKDJ_HAS_LIBUSB=1)
    endif()
endif()

# ---- SQLCipher ------------------------------------------------------------
# Reads a connected device's Rekordbox OneLibrary tracks and identity from its
# encrypted device database. Linux and macOS builds require it so device
# identity behaves consistently on both supported desktop platforms.
add_library(ThirdParty::SQLCipher INTERFACE IMPORTED)
if(WIN32)
    find_package(sqlcipher CONFIG QUIET)
endif()
if(TARGET sqlcipher::sqlcipher)
    message(STATUS "Enabling RB OneLibrary support via SQLCipher")
    target_compile_definitions(ThirdParty::SQLCipher INTERFACE BROCKDJ_HAVE_SQLCIPHER=1)
    get_target_property(_sqlcipher_includes sqlcipher::sqlcipher INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_include IN LISTS _sqlcipher_includes)
        if(EXISTS "${_include}/sqlcipher/sqlite3.h")
            target_include_directories(ThirdParty::SQLCipher INTERFACE "${_include}/sqlcipher")
        endif()
    endforeach()
    target_link_libraries(ThirdParty::SQLCipher INTERFACE sqlcipher::sqlcipher)
elseif(PkgConfig_FOUND)
    pkg_check_modules(SQLCIPHER QUIET IMPORTED_TARGET sqlcipher)
    if(TARGET PkgConfig::SQLCIPHER)
        message(STATUS "Enabling read-only Rekordbox OneLibrary support via SQLCipher")
        target_compile_definitions(ThirdParty::SQLCipher INTERFACE BROCKDJ_HAVE_SQLCIPHER=1)
        if(UNIX AND NOT APPLE)
            # SQLCipher exports the same sqlite3_* symbols as the system SQLite
            # used by Qt's QSQLITE driver. Linking it would put those symbols in
            # the global scope and make libsqlite3 call into SQLCipher, crashing
            # at startup. Linux therefore loads SQLCipher privately via dlopen().
            find_library(BROCKDJ_SQLCIPHER_LIBRARY NAMES sqlcipher
                HINTS ${SQLCIPHER_LIBRARY_DIRS} NO_CACHE)
            if(NOT BROCKDJ_SQLCIPHER_LIBRARY OR NOT CMAKE_OBJDUMP)
                message(FATAL_ERROR "The SQLCipher shared library and objdump are required for runtime deployment")
            endif()
            set(_sqlcipher_soname "")
            execute_process(COMMAND "${CMAKE_OBJDUMP}" -p "${BROCKDJ_SQLCIPHER_LIBRARY}"
                OUTPUT_VARIABLE _sqlcipher_objdump
                ERROR_VARIABLE _sqlcipher_objdump_error
                RESULT_VARIABLE _sqlcipher_objdump_result)
            if(_sqlcipher_objdump_result EQUAL 0 AND _sqlcipher_objdump MATCHES "SONAME[ \t]+([^ \t\r\n]+)")
                set(_sqlcipher_soname "${CMAKE_MATCH_1}")
            endif()
            if(NOT _sqlcipher_soname)
                message(FATAL_ERROR "Cannot read SQLCipher SONAME from ${BROCKDJ_SQLCIPHER_LIBRARY}: ${_sqlcipher_objdump_error}")
            endif()
            message(STATUS "Loading SQLCipher at runtime as ${_sqlcipher_soname}")
            target_include_directories(ThirdParty::SQLCipher INTERFACE ${SQLCIPHER_INCLUDE_DIRS})
            target_compile_definitions(ThirdParty::SQLCipher INTERFACE
                BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY="${_sqlcipher_soname}")
            target_link_libraries(ThirdParty::SQLCipher INTERFACE ${CMAKE_DL_LIBS})
        else()
            target_link_libraries(ThirdParty::SQLCipher INTERFACE PkgConfig::SQLCIPHER)
        endif()
    endif()
endif()
if((UNIX OR APPLE) AND NOT TARGET PkgConfig::SQLCIPHER)
    message(FATAL_ERROR
        "SQLCipher is required for Rekordbox OneLibrary browsing and device identity. "
        "Install libsqlcipher-dev on Linux or sqlcipher with Homebrew on macOS.")
endif()

# ---- TagLib ---------------------------------------------------------------
if(NOT TARGET ThirdParty::TagLib)
    add_library(ThirdParty::TagLib INTERFACE IMPORTED)
endif()

set(_taglib_found FALSE)
find_package(TagLib QUIET CONFIG)
if(TARGET TagLib::TagLib)
    target_link_libraries(ThirdParty::TagLib INTERFACE TagLib::TagLib)
    set(_taglib_found TRUE)
elseif(TARGET TagLib::tag)
    target_link_libraries(ThirdParty::TagLib INTERFACE TagLib::tag)
    set(_taglib_found TRUE)
endif()

if(NOT _taglib_found AND PkgConfig_FOUND)
    pkg_check_modules(TAGLIB QUIET IMPORTED_TARGET taglib)
    if(TARGET PkgConfig::TAGLIB)
        target_link_libraries(ThirdParty::TagLib INTERFACE PkgConfig::TAGLIB)
        set(_taglib_found TRUE)
    endif()
endif()

if(NOT _taglib_found)
    find_path(TAGLIB_INCLUDE_DIR NAMES taglib/tag.h)
    find_library(TAGLIB_LIBRARY NAMES taglib)
    if(TAGLIB_INCLUDE_DIR AND TAGLIB_LIBRARY)
        _rdbj_define_imported_binary_target(ThirdPartyTagLibBinary "${TAGLIB_INCLUDE_DIR}" "${TAGLIB_LIBRARY}")
        target_link_libraries(ThirdParty::TagLib INTERFACE ThirdPartyTagLibBinary)
        set(_taglib_found TRUE)
    endif()
endif()

if(NOT _taglib_found)
    message(FATAL_ERROR "TagLib not found. Install taglib development files for your platform.")
endif()

# ---- KeyFinder ------------------------------------------------------------
if(NOT TARGET ThirdParty::KeyFinder)
    add_library(ThirdParty::KeyFinder INTERFACE IMPORTED)
endif()

set(_keyfinder_found FALSE)
find_package(KeyFinder QUIET CONFIG)
if(TARGET KeyFinder::KeyFinder)
    target_link_libraries(ThirdParty::KeyFinder INTERFACE KeyFinder::KeyFinder)
    set(_keyfinder_found TRUE)
elseif(TARGET KeyFinder::keyfinder)
    target_link_libraries(ThirdParty::KeyFinder INTERFACE KeyFinder::keyfinder)
    set(_keyfinder_found TRUE)
endif()

if(NOT _keyfinder_found AND PkgConfig_FOUND)
    pkg_check_modules(KEYFINDER QUIET IMPORTED_TARGET libkeyfinder)
    if(TARGET PkgConfig::KEYFINDER)
        target_link_libraries(ThirdParty::KeyFinder INTERFACE PkgConfig::KEYFINDER)
        set(_keyfinder_found TRUE)
    endif()
endif()

if(NOT _keyfinder_found)
    find_path(KEYFINDER_INCLUDE_DIR NAMES keyfinder/keyfinder.h)
    find_library(KEYFINDER_LIBRARY NAMES keyfinder libkeyfinder)
    if(KEYFINDER_INCLUDE_DIR AND KEYFINDER_LIBRARY)
        _rdbj_define_imported_binary_target(ThirdPartyKeyFinderBinary "${KEYFINDER_INCLUDE_DIR}" "${KEYFINDER_LIBRARY}")
        target_link_libraries(ThirdParty::KeyFinder INTERFACE ThirdPartyKeyFinderBinary)
        set(_keyfinder_found TRUE)
    endif()
endif()

if(NOT _keyfinder_found)
    message(FATAL_ERROR "libkeyfinder not found. Install libkeyfinder development files for your platform.")
endif()

# ---- RubberBand -----------------------------------------------------------
if(NOT TARGET ThirdParty::RubberBand)
    add_library(ThirdParty::RubberBand INTERFACE IMPORTED)
endif()

set(_rubberband_found FALSE)
find_package(RubberBand QUIET CONFIG)
if(TARGET RubberBand::rubberband)
    target_link_libraries(ThirdParty::RubberBand INTERFACE RubberBand::rubberband)
    set(_rubberband_found TRUE)
endif()

if(NOT _rubberband_found AND PkgConfig_FOUND)
    pkg_check_modules(RUBBERBAND QUIET IMPORTED_TARGET rubberband)
    if(TARGET PkgConfig::RUBBERBAND)
        target_link_libraries(ThirdParty::RubberBand INTERFACE PkgConfig::RUBBERBAND)
        set(_rubberband_found TRUE)
    endif()
endif()

if(NOT _rubberband_found)
    find_path(RUBBERBAND_INCLUDE_DIR NAMES rubberband/RubberBandStretcher.h)
    find_library(RUBBERBAND_LIBRARY NAMES rubberband)
    if(RUBBERBAND_INCLUDE_DIR AND RUBBERBAND_LIBRARY)
        _rdbj_define_imported_binary_target(ThirdPartyRubberBandBinary "${RUBBERBAND_INCLUDE_DIR}" "${RUBBERBAND_LIBRARY}")
        target_link_libraries(ThirdParty::RubberBand INTERFACE ThirdPartyRubberBandBinary)
        set(_rubberband_found TRUE)
    endif()
endif()

if(NOT _rubberband_found)
    message(FATAL_ERROR "RubberBand not found. Install rubberband development files for your platform.")
endif()

# ---- Shared ONNX Runtime (pinned Microsoft packages) --------------
option(BROCKDJ_REQUIRE_STEMS "Fail configuration if stems support is disabled" OFF)
# Clear obsolete SDK cache entries when upgrading an existing build tree.
foreach(_obsolete BROCKDJ_BUILD_ONNXRUNTIME ONNXRUNTIME_LIBRARY ONNXRUNTIME_INCLUDE_DIR ONNXRUNTIME_RUNTIME_DLL)
    unset(${_obsolete} CACHE)
endforeach()
set(BROCKDJ_HAS_ONNXRUNTIME 0)
if(BROCKDJ_ENABLE_STEMS OR BROCKDJ_ENABLE_BEAT_THIS OR BROCKDJ_ENABLE_LINKSEG)
    include(cmake/OnnxRuntime.cmake)
endif()
if(BROCKDJ_REQUIRE_STEMS AND (NOT BROCKDJ_ENABLE_STEMS OR NOT BROCKDJ_HAS_ONNXRUNTIME))
    message(FATAL_ERROR "Stems were required but ONNX Runtime is unavailable")
endif()

function(brockdj_link_onnxruntime target)
    target_link_libraries(${target} PRIVATE ThirdPartyOnnxRuntime ${CMAKE_DL_LIBS})
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${ONNXRUNTIME_RUNTIME_DLLS} "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    else()
        set_property(TARGET ${target} APPEND PROPERTY BUILD_RPATH "${_ort_lib_dir}")
    endif()
endfunction()

# ---- ALSA (Linux only) ----------------------------------------------------
if(UNIX AND NOT APPLE)
    if(NOT TARGET ThirdParty::ALSA)
        add_library(ThirdParty::ALSA INTERFACE IMPORTED)
    endif()

    set(_alsa_found FALSE)
    if(PkgConfig_FOUND)
        pkg_check_modules(ALSA QUIET IMPORTED_TARGET alsa)
        if(TARGET PkgConfig::ALSA)
            target_link_libraries(ThirdParty::ALSA INTERFACE PkgConfig::ALSA)
            set(_alsa_found TRUE)
        endif()
    endif()

    if(NOT _alsa_found)
        find_path(ALSA_INCLUDE_DIR NAMES alsa/asoundlib.h)
        find_library(ALSA_LIBRARY NAMES asound)
        if(ALSA_INCLUDE_DIR AND ALSA_LIBRARY)
            _rdbj_define_imported_binary_target(ThirdPartyALSABinary "${ALSA_INCLUDE_DIR}" "${ALSA_LIBRARY}")
            target_link_libraries(ThirdParty::ALSA INTERFACE ThirdPartyALSABinary)
            set(_alsa_found TRUE)
        endif()
    endif()

    if(NOT _alsa_found)
        message(FATAL_ERROR "ALSA not found on Linux. Install alsa development files.")
    endif()
endif()

# ---- Signalsmith (header-only, MIT) ---------------------------------------
set(SIGNALSMITH_USE_IPP OFF CACHE BOOL "" FORCE)
set(SIGNALSMITH_USE_PFFFT OFF CACHE BOOL "" FORCE)
set(SIGNALSMITH_USE_PFFFT_DOUBLE OFF CACHE BOOL "" FORCE)
set(SIGNALSMITH_USE_XSIMD OFF CACHE BOOL "" FORCE)
set(SIGNALSMITH_USE_XSIMD_DISPATCH OFF CACHE BOOL "" FORCE)
set(SIGNALSMITH_USE_CMSISDSP OFF CACHE BOOL "" FORCE)

function(_rdbj_add_signalsmith_header_target target_name source_dir header_path)
    set(_signalsmith_include_dir "${CMAKE_CURRENT_SOURCE_DIR}/${source_dir}/include")
    set(_signalsmith_header "${_signalsmith_include_dir}/${header_path}")
    if(NOT EXISTS "${_signalsmith_header}")
        message(FATAL_ERROR
            "Required Signalsmith dependency is missing: ${_signalsmith_header}\n"
            "Run: git submodule update --init --recursive")
    endif()

    if(NOT TARGET ${target_name})
        add_library(${target_name} INTERFACE)
        target_include_directories(${target_name} INTERFACE "${_signalsmith_include_dir}")
    endif()
endfunction()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/signalsmith-linear/CMakeLists.txt")
    add_subdirectory(libs/signalsmith-linear EXCLUDE_FROM_ALL)
else()
    _rdbj_add_signalsmith_header_target(signalsmith-linear
        libs/signalsmith-linear signalsmith-linear/linear.h)
endif()

if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/signalsmith-dsp/perf.h")
    # Provide MSVC ARM64 intrinsics in the generated copy of the pinned header.
    set(_dsp_source "${CMAKE_CURRENT_SOURCE_DIR}/libs/signalsmith-dsp")
    set(_dsp_build "${CMAKE_CURRENT_BINARY_DIR}/signalsmith-dsp")
    file(GLOB _dsp_headers CONFIGURE_DEPENDS
        RELATIVE "${_dsp_source}" "${_dsp_source}/*.h" "${_dsp_source}/include/signalsmith-dsp/*.h")
    list(REMOVE_ITEM _dsp_headers perf.h)
    foreach(_header IN LISTS _dsp_headers)
        configure_file("${_dsp_source}/${_header}" "${_dsp_build}/${_header}" COPYONLY)
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_dsp_source}/perf.h")
    file(READ "${_dsp_source}/perf.h" _dsp_perf)
    string(REPLACE "#\tinclude <xmmintrin.h>"
        "#\tinclude <xmmintrin.h>\n#elif defined(_MSC_VER) && defined(_M_ARM64)\n#\tinclude <intrin.h>"
        _dsp_perf "${_dsp_perf}")
    string(REPLACE "#elif (defined (__ARM_NEON) || defined (__ARM_NEON__))" [=[
#elif defined(_MSC_VER) && defined(_M_ARM64)
	class StopDenormals {
		long long status;
	public:
		StopDenormals() : status(_ReadStatusReg(ARM64_FPCR)) {
			_WriteStatusReg(ARM64_FPCR, status | 0x01000000); // Flush to Zero
		}
		~StopDenormals() {
			_WriteStatusReg(ARM64_FPCR, status);
		}
	};
#elif (defined (__ARM_NEON) || defined (__ARM_NEON__))]=]
        _dsp_perf "${_dsp_perf}")
    file(CONFIGURE OUTPUT "${_dsp_build}/perf.h" CONTENT "${_dsp_perf}" @ONLY)
    add_library(signalsmith-dsp INTERFACE)
    target_include_directories(signalsmith-dsp INTERFACE "${_dsp_build}/include")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/signalsmith-dsp/CMakeLists.txt")
    add_subdirectory(libs/signalsmith-dsp EXCLUDE_FROM_ALL)
else()
    _rdbj_add_signalsmith_header_target(signalsmith-dsp
        libs/signalsmith-dsp signalsmith-dsp/delay.h)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/signalsmith-stretch/CMakeLists.txt")
    add_subdirectory(libs/signalsmith-stretch EXCLUDE_FROM_ALL)
else()
    _rdbj_add_signalsmith_header_target(signalsmith-stretch
        libs/signalsmith-stretch signalsmith-stretch/signalsmith-stretch.h)
    target_link_libraries(signalsmith-stretch INTERFACE signalsmith-linear)
endif()

add_library(ThirdParty::SignalsmithLinear ALIAS signalsmith-linear)
add_library(ThirdParty::SignalsmithDSP ALIAS signalsmith-dsp)
add_library(ThirdParty::SignalsmithStretch ALIAS signalsmith-stretch)

block(SCOPE_FOR VARIABLES)
    # JUCE builds its host-side juceaide tool in the Custom configuration.
    # Keep that fallback local to JUCE so it does not affect app dependencies.
    if(NOT DEFINED CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO)
        set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO "RelWithDebInfo;Release;")
    endif()
    string(APPEND CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO ";Custom")
    add_subdirectory(libs/JUCE)
endblock()

# Native AAC and Apple Lossless decoding for the shared JUCE format registry.
# macOS already supplies both codecs through JUCE's Core Audio reader.
add_library(brockdj_audio_formats INTERFACE)
if(NOT APPLE)
    target_sources(brockdj_audio_formats INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/formats/M4aAudioFormat.cpp")
    if(WIN32)
        find_package(FFMPEG REQUIRED)
        target_include_directories(brockdj_audio_formats SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
        target_link_directories(brockdj_audio_formats INTERFACE ${FFMPEG_LIBRARY_DIRS})
        target_link_libraries(brockdj_audio_formats INTERFACE ${FFMPEG_LIBRARIES})
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(BROCKDJ_FFMPEG REQUIRED IMPORTED_TARGET
            libavformat>=59.27.100 libavcodec>=59.37.100 libavutil>=57.28.100)
        target_link_libraries(brockdj_audio_formats INTERFACE PkgConfig::BROCKDJ_FFMPEG)
    endif()
endif()

# Ableton Link — header-only library for tempo/beat sync
# Disable tests and examples; we only need the Ableton::Link imported target.
set(LINK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
include(libs/link/AbletonLinkConfig.cmake)
# Ableton Link's compatibility include sets a directory-wide C++17 default.
# BrockDJ owns the application baseline and reapplies it for all later targets.
set(CMAKE_CXX_STANDARD 23)

set(_icons_dir "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons")
set(_icons_generated "${_icons_dir}/generated")
set(_icons_ready FALSE)
if(EXISTS "${_icons_generated}/256.png")
    set(_icons_ready TRUE)
endif()

juce_add_console_app(${PROJECT_NAME}
    PRODUCT_NAME "BrockDJ"
    COMPANY_NAME "Ramsbrock.net"
)

target_sources(${PROJECT_NAME} PRIVATE src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE brockdj_audio_formats)

# Explicit production sources and resources, grouped by domain.
include(cmake/EngineLibrary.cmake)
add_library(brockdj_engine_usb STATIC
    src/library/devices/EngineLibrary.cpp
    src/library/usb/EngineUsbWriter.cpp)
target_include_directories(brockdj_engine_usb PRIVATE src)
target_link_libraries(brockdj_engine_usb PRIVATE DjInterop Qt6::Core Qt6::Sql ThirdParty::TagLib)
target_compile_features(brockdj_engine_usb PRIVATE cxx_std_23)
target_sources(BrockDJ PRIVATE src/link/LinkEdits.cpp)
target_link_libraries(BrockDJ PRIVATE brockdj_engine_usb)
add_subdirectory(src)

# Pack QML files into the binary under URI "DJSoftware".
set(_rdbj_qml_module_options)
if(NOT RDBJ_ENABLE_QML_CACHEGEN)
    list(APPEND _rdbj_qml_module_options NO_CACHEGEN)
endif()

set_source_files_properties(
    src/qml/components/UiTheme.qml
    src/qml/components/ScreenFocus.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(${PROJECT_NAME}
    ${_rdbj_qml_module_options}
    URI DJSoftware
    VERSION 1.0
    RESOURCE_PREFIX "/"
    QML_FILES
        ${BROCKDJ_QML_FILES}
    RESOURCES
        assets/fonts/InterVariable.ttf
)


target_include_directories(${PROJECT_NAME} PRIVATE
    src
    src/deck
    src/deck/scratch
    src/waveform/render
    src/controllers
    src/controllers/midi
    src/analysis
    src/domain
    src/app
)

set(_brockdj_build_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    set(_brockdj_build_arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE
    BROCKDJ_VERSION="${PROJECT_VERSION}"
    BROCKDJ_BUILD_ARCH="${_brockdj_build_arch}"
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_MP3AUDIOFORMAT=1
)

if(WIN32)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WINSOCK_DEPRECATED_NO_WARNINGS=1
    )

    target_link_libraries(${PROJECT_NAME} PRIVATE
        wininet
        ws2_32
        iphlpapi
    )

endif()

if(UNIX AND NOT APPLE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        JUCE_ALSA=1
        JUCE_ALSA_SEQ=1
    )
else()
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        JUCE_ALSA=0
        JUCE_ALSA_SEQ=0
    )
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    juce::juce_core
    juce::juce_data_structures
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_dsp
    juce::juce_events
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Network
    ThirdParty::TagLib
    ThirdParty::KeyFinder
    ThirdParty::RubberBand
    ThirdParty::SignalsmithDSP
    ThirdParty::SignalsmithStretch
    ThirdParty::SQLCipher
    Ableton::Link
)

if(UNIX AND NOT APPLE)
    file(GENERATE OUTPUT "$<TARGET_FILE:${PROJECT_NAME}>.sqlcipher-runtime"
        CONTENT "${BROCKDJ_SQLCIPHER_LIBRARY}\n${_sqlcipher_soname}\n")
endif()

set(BROCKDJ_HAS_BEAT_THIS 0)
include(cmake/BeatThis.cmake)
include(cmake/LinkSeg.cmake)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    BROCKDJ_HAS_ONNXRUNTIME=$<AND:$<BOOL:${BROCKDJ_ENABLE_STEMS}>,$<BOOL:${BROCKDJ_HAS_ONNXRUNTIME}>>
    BROCKDJ_HAS_BEAT_THIS=${BROCKDJ_HAS_BEAT_THIS}
    BROCKDJ_HAS_LINKSEG=${BROCKDJ_HAS_LINKSEG})
if(BROCKDJ_HAS_BEAT_THIS)
    target_sources(${PROJECT_NAME} PRIVATE
        src/analysis/neural/BeatThis.cpp
        src/analysis/neural/BeatThisGrid.cpp
        src/analysis/neural/BeatThisTools.cpp)
    if(APPLE)
        set(_beat_runtime_dir "$<TARGET_BUNDLE_CONTENT_DIR:${PROJECT_NAME}>/Resources/models/beat_this")
    else()
        set(_beat_runtime_dir "$<TARGET_FILE_DIR:${PROJECT_NAME}>/models/beat_this")
    endif()
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_beat_runtime_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_beat_this_model}"
            "${CMAKE_SOURCE_DIR}/assets/models/beat_this/manifest.json"
            "${CMAKE_SOURCE_DIR}/assets/models/beat_this/LICENSE"
            "${_beat_runtime_dir}"
        VERBATIM)
endif()
if(BROCKDJ_HAS_LINKSEG)
    target_sources(${PROJECT_NAME} PRIVATE src/analysis/neural/LinkSeg.cpp)
    set(_linkseg_license "${CMAKE_CURRENT_SOURCE_DIR}/assets/models/linkseg/LICENSE-port.txt")
    set_source_files_properties("${_linkseg_model}" PROPERTIES QT_RESOURCE_ALIAS linkseg_7c.onnx)
    set_source_files_properties("${_linkseg_manifest}" PROPERTIES QT_RESOURCE_ALIAS manifest.json)
    set_source_files_properties("${_linkseg_license}" PROPERTIES QT_RESOURCE_ALIAS LICENSE-port.txt)
    qt_add_resources(${PROJECT_NAME} linkseg_model PREFIX "/models/linkseg"
        FILES "${_linkseg_model}" "${_linkseg_manifest}" "${_linkseg_license}")
endif()
if(BROCKDJ_HAS_ONNXRUNTIME)
    brockdj_link_onnxruntime(${PROJECT_NAME})
endif()
if(BROCKDJ_HAS_ONNXRUNTIME AND BROCKDJ_ENABLE_STEMS)
    # Built only on explicit request; does not affect normal application builds.
    add_executable(BrockDJ_stem_inference_benchmark EXCLUDE_FROM_ALL
        tests/stems/stem_inference_benchmark.cpp src/stems/StemInference.cpp)
    set_target_properties(BrockDJ_stem_inference_benchmark PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_include_directories(BrockDJ_stem_inference_benchmark PRIVATE src)
    target_link_libraries(BrockDJ_stem_inference_benchmark PRIVATE Threads::Threads)
    target_compile_features(BrockDJ_stem_inference_benchmark PRIVATE cxx_std_23)
    target_compile_definitions(BrockDJ_stem_inference_benchmark PRIVATE BROCKDJ_HAS_ONNXRUNTIME=1)
    brockdj_link_onnxruntime(BrockDJ_stem_inference_benchmark)
endif()

if(TARGET Qt6::Bluetooth)
    target_link_libraries(BrockDJ PRIVATE Qt6::Bluetooth)
    target_compile_definitions(BrockDJ PRIVATE BROCKDJ_HAS_QT_BLUETOOTH=1)
endif()

if(APPLE)
    find_library(BROCKDJ_DISK_ARBITRATION DiskArbitration REQUIRED)
    find_library(BROCKDJ_CORE_FOUNDATION CoreFoundation REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE "${BROCKDJ_DISK_ARBITRATION}" "${BROCKDJ_CORE_FOUNDATION}")
elseif(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE Setupapi Cfgmgr32)
    target_sources(${PROJECT_NAME} PRIVATE src/controllers/flx10/Flx10WindowsHidTransport.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE hid winmm)
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        ThirdParty::ALSA
        Qt6::DBus
    )

    target_compile_definitions(${PROJECT_NAME} PRIVATE BROCKDJ_HAS_QT_DBUS=1)

    if(TARGET PkgConfig::JACK)
        target_link_libraries(${PROJECT_NAME} PRIVATE
            PkgConfig::JACK
        )
    endif()

    if(TARGET PkgConfig::LIBUSB)
        target_link_libraries(${PROJECT_NAME} PRIVATE
            PkgConfig::LIBUSB
        )
    endif()
endif()

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)

if(APPLE)
    find_library(BROCKDJ_IOKIT_FRAMEWORK IOKit REQUIRED)
    find_library(BROCKDJ_COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_sources(${PROJECT_NAME} PRIVATE
        src/controllers/flx10/Flx10MacHidTransport.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        "${BROCKDJ_IOKIT_FRAMEWORK}" "${BROCKDJ_COREFOUNDATION_FRAMEWORK}")
endif()

option(BROCKDJ_TESTS_ONLY "Exclude the GUI application from the default test build" OFF)
if(BROCKDJ_TESTS_ONLY)
    set_target_properties(${PROJECT_NAME} PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()

if(BROCKDJ_ENABLE_NATIVE_ARCH)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
        target_compile_options(${PROJECT_NAME} PRIVATE
            $<$<CONFIG:Release>:-march=native>
        )
    elseif(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|i[3-6]86)$"
           AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${PROJECT_NAME} PRIVATE
            $<$<CONFIG:Release>:-march=native>
        )
    endif()
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "BrockDJ"
        MACOSX_BUNDLE_GUI_IDENTIFIER "net.ramsbrock.brockdj"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "Copyright Ramsbrock.net"
    )
endif()

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/platform/windows/WindowsHeaderCompat.h")
endif()

# ── App Icons ─────────────────────────────────────────────────────────────────
# Run scripts/generate_icons.sh first; then re-run CMake to pick up the icons.
if(_icons_ready)
    # All platforms: embed PNG sizes via QRC for QGuiApplication::setWindowIcon().
    target_sources(${PROJECT_NAME} PRIVATE "${_icons_dir}/icons.qrc")

    if(WIN32 AND EXISTS "${_icons_generated}/appicon.ico")
        # Windows: also embed .ico directly in the executable for Explorer/taskbar.
        target_sources(${PROJECT_NAME} PRIVATE "${_icons_dir}/windows/appicon.rc")
    endif()

    if(APPLE AND EXISTS "${_icons_generated}/AppIcon.icns")
        # macOS: bundle the .icns so the Dock / Finder show the right icon.
        target_sources(${PROJECT_NAME} PRIVATE "${_icons_generated}/AppIcon.icns")
        set_source_files_properties("${_icons_generated}/AppIcon.icns"
            PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            MACOSX_BUNDLE_ICON_FILE AppIcon.icns)
    endif()
else()
    message(STATUS "Icon resources not found — run scripts/generate_icons.sh then re-run CMake.")
endif()

# ── Smoke tests ───────────────────────────────────────────────────────────────
# Tests are opt-in (-DBUILD_TESTING=ON) so a normal build only compiles the app.
option(BUILD_TESTING "Build the BrockDJ test suite" OFF)
include(CTest)

if(BUILD_TESTING)
if(BROCKDJ_HAS_LINKSEG AND NOT BROCKDJ_TESTS_ONLY)
    add_test(NAME linkseg_cpu COMMAND ${PROJECT_NAME} --linkseg-smoke)
    set_tests_properties(linkseg_cpu PROPERTIES TIMEOUT 60
        ENVIRONMENT "BROCKDJ_LINKSEG_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/analysis/fixtures/linkseg")
endif()
if(BROCKDJ_HAS_BEAT_THIS)
    add_test(NAME beat_this_cpu COMMAND ${PROJECT_NAME} --beat-this-smoke)
endif()

if(NOT BROCKDJ_TESTS_ONLY)
    add_test(NAME ci_runtime_smoke COMMAND BrockDJ --ci-runtime-smoke-test)
    set_tests_properties(ci_runtime_smoke PROPERTIES TIMEOUT 70
        ENVIRONMENT "BROCKDJ_CI_M4A_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/audio/fixtures/m4a")
    add_test(NAME startup_close_smoke COMMAND BrockDJ --ci-startup-smoke-test)
    set_tests_properties(startup_close_smoke PROPERTIES TIMEOUT 40)
    add_test(NAME startup_dual_screen_smoke COMMAND BrockDJ --ci-startup-smoke-test)
    set_tests_properties(startup_dual_screen_smoke PROPERTIES TIMEOUT 60
        ENVIRONMENT "BROCKDJ_TEST_DUAL_START=1")
    add_test(NAME startup_early_close_smoke COMMAND BrockDJ --ci-startup-early-close-test)
    set_tests_properties(startup_early_close_smoke PROPERTIES TIMEOUT 40)
endif()

find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(BrockDJ_dj_link_tests tests/dj_link_tests.cpp src/link/LinkEdits.cpp src/link/DjLinkProtocol.cpp src/link/LinkCatalog.cpp src/link/LinkSource.cpp src/link/LinkSource.h src/link/StageState.cpp)
target_include_directories(BrockDJ_dj_link_tests PRIVATE src)
target_link_libraries(BrockDJ_dj_link_tests PRIVATE Qt6::Core Qt6::Sql Qt6::Network Qt6::Gui Qt6::Test)
target_compile_features(BrockDJ_dj_link_tests PRIVATE cxx_std_23)
add_test(NAME dj_link COMMAND BrockDJ_dj_link_tests)

add_executable(BrockDJ_song_request_tests tests/requests/song_request_tests.cpp
    src/requests/SongRequestStore.cpp src/requests/SongRequestEndpoint.cpp src/requests/SongRequestServer.cpp src/requests/SongMatcher.cpp)
target_include_directories(BrockDJ_song_request_tests PRIVATE src)
target_link_libraries(BrockDJ_song_request_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
target_compile_features(BrockDJ_song_request_tests PRIVATE cxx_std_23)
add_test(NAME song_requests COMMAND BrockDJ_song_request_tests)
set_tests_properties(song_requests PROPERTIES TIMEOUT 60)

add_executable(BrockDJ_song_matcher_tests tests/requests/song_matcher_tests.cpp src/requests/SongMatcher.cpp)
target_include_directories(BrockDJ_song_matcher_tests PRIVATE src)
target_link_libraries(BrockDJ_song_matcher_tests PRIVATE Qt6::Core Qt6::Test)
target_compile_features(BrockDJ_song_matcher_tests PRIVATE cxx_std_23)
add_test(NAME song_matcher COMMAND BrockDJ_song_matcher_tests)
set_tests_properties(song_matcher PROPERTIES TIMEOUT 60)

add_executable(BrockDJ_brock_link_tests tests/link/brock_link_tests.cpp src/link/brock/BrockLinkManager.cpp src/link/brock/BrockLinkManager.h src/link/brock/BrockLinkRemoteDeck.h src/link/brock/BrockLinkTransfer.cpp src/link/brock/BrockLinkTransfer.h src/link/brock/BrockLinkCodec.h src/link/brock/BrockLinkSecurity.h src/link/brock/BrockLinkProtocol.h)
target_include_directories(BrockDJ_brock_link_tests PRIVATE src)
target_link_libraries(BrockDJ_brock_link_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
target_compile_features(BrockDJ_brock_link_tests PRIVATE cxx_std_23)
add_test(NAME brock_link COMMAND BrockDJ_brock_link_tests)
set_tests_properties(brock_link PROPERTIES TIMEOUT 60)

add_executable(BrockDJ_ui_scale_tests tests/ui/ui_scale_tests.cpp)
target_include_directories(BrockDJ_ui_scale_tests PRIVATE src)
target_link_libraries(BrockDJ_ui_scale_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_ui_scale_tests PRIVATE cxx_std_23)
add_test(NAME ui_scale COMMAND BrockDJ_ui_scale_tests)

add_executable(BrockDJ_waveform_zoom_tests tests/ui/waveform_zoom_tests.cpp)
target_include_directories(BrockDJ_waveform_zoom_tests PRIVATE src)
target_link_libraries(BrockDJ_waveform_zoom_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_waveform_zoom_tests PRIVATE cxx_std_23)
add_test(NAME waveform_zoom COMMAND BrockDJ_waveform_zoom_tests)

add_executable(BrockDJ_ui_layout_tests tests/ui/ui_layout_tests.cpp)
target_compile_features(BrockDJ_ui_layout_tests PRIVATE cxx_std_23)
add_test(NAME ui_layout COMMAND BrockDJ_ui_layout_tests)

add_executable(BrockDJ_qml_component_tests tests/ui/qml_component_tests.cpp src/app/ControlClock.cpp)
target_include_directories(BrockDJ_qml_component_tests PRIVATE src)
target_compile_definitions(BrockDJ_qml_component_tests PRIVATE BROCKDJ_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(BrockDJ_qml_component_tests PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
target_compile_features(BrockDJ_qml_component_tests PRIVATE cxx_std_23)
add_test(NAME qml_component COMMAND BrockDJ_qml_component_tests)
qt_add_shaders(BrockDJ_qml_component_tests "test_sidebar_shaders"
    PREFIX "/shaders"
    BASE "src/qml/performance"
    FILES "src/qml/performance/sidebarblur.frag" "src/qml/performance/modalblur.frag"
)

add_executable(BrockDJ_waveform_render_stability_tests
    tests/waveform/waveform_render_stability_tests.cpp)
target_include_directories(BrockDJ_waveform_render_stability_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_render_stability_tests PRIVATE cxx_std_23)
add_test(NAME waveform_render_stability COMMAND BrockDJ_waveform_render_stability_tests)

add_executable(BrockDJ_waveform_render_tile_tests
    tests/waveform/waveform_render_tile_tests.cpp
    src/waveform/render/WaveformTileRasterizer.cpp
    src/waveform/WaveformAggregator.cpp
    src/waveform/WaveformLineStore.cpp)
target_include_directories(BrockDJ_waveform_render_tile_tests PRIVATE src)
target_link_libraries(BrockDJ_waveform_render_tile_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_waveform_render_tile_tests PRIVATE cxx_std_23)
add_test(NAME waveform_render_tiles COMMAND BrockDJ_waveform_render_tile_tests)

add_executable(BrockDJ_stem_waveform_animation_tests
    tests/waveform/stem_waveform_animation_tests.cpp
    src/waveform/render/StemWaveformTextureNode.cpp)
target_include_directories(BrockDJ_stem_waveform_animation_tests PRIVATE src)
target_link_libraries(BrockDJ_stem_waveform_animation_tests PRIVATE Qt6::Gui Qt6::Quick Qt6::Test)
target_compile_features(BrockDJ_stem_waveform_animation_tests PRIVATE cxx_std_23)
qt_add_shaders(BrockDJ_stem_waveform_animation_tests "test_stem_waveform_shaders"
    PREFIX "/shaders"
    BASE "src/waveform/render"
    FILES "src/waveform/render/stemwaveform.vert" "src/waveform/render/stemwaveform.frag")
add_test(NAME stem_waveform_animation COMMAND BrockDJ_stem_waveform_animation_tests)
set_tests_properties(stem_waveform_animation PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

add_executable(BrockDJ_waveform_visual_style_tests
    tests/waveform/waveform_visual_style_tests.cpp
    src/waveform/render/WaveformTileRasterizer.cpp
    src/waveform/WaveformAggregator.cpp
    src/waveform/WaveformLineStore.cpp)
target_include_directories(BrockDJ_waveform_visual_style_tests PRIVATE src)
target_link_libraries(BrockDJ_waveform_visual_style_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_waveform_visual_style_tests PRIVATE cxx_std_23)
add_test(NAME waveform_visual_style COMMAND BrockDJ_waveform_visual_style_tests)

add_executable(BrockDJ_smoke_tests
    tests/smoke/smoke_tests.cpp
    tests/smoke/mixer_dsp_smoke.cpp
    src/audio/DeckChannelProcessor.cpp
    src/fx/FxProcessor.cpp
    src/audio/internal/BrickwallLimiter.cpp
)

target_include_directories(BrockDJ_smoke_tests PRIVATE
    src
    src/analysis
    src/controllers
    src/domain
    src/deck
)

target_link_libraries(BrockDJ_smoke_tests PRIVATE
    Qt6::Core
    Qt6::Gui
    juce::juce_core
    juce::juce_data_structures
    juce::juce_audio_basics
    juce::juce_dsp
    juce::juce_events
    ThirdParty::SignalsmithDSP
)
target_compile_definitions(BrockDJ_smoke_tests PRIVATE
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
)
target_compile_features(BrockDJ_smoke_tests PRIVATE cxx_std_23)

add_test(NAME smoke COMMAND BrockDJ_smoke_tests)

add_executable(BrockDJ_mixer_dsp_tests
    tests/audio/mixer_dsp_tests.cpp
    src/audio/DeckChannelProcessor.cpp
    src/fx/FxProcessor.cpp
    src/audio/internal/BrickwallLimiter.cpp
)
target_include_directories(BrockDJ_mixer_dsp_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_mixer_dsp_tests PRIVATE Qt6::Core Qt6::Gui juce::juce_core juce::juce_data_structures juce::juce_audio_basics juce::juce_dsp juce::juce_events ThirdParty::SignalsmithDSP)
target_compile_definitions(BrockDJ_mixer_dsp_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_mixer_dsp_tests PRIVATE cxx_std_23)
add_test(NAME mixer_dsp COMMAND BrockDJ_mixer_dsp_tests)

add_executable(BrockDJ_set_recorder_tests tests/audio/set_recorder_tests.cpp src/audio/SetRecorder.cpp src/audio/SetRecorder.h)
target_include_directories(BrockDJ_set_recorder_tests PRIVATE src)
target_link_libraries(BrockDJ_set_recorder_tests PRIVATE Qt6::Core juce::juce_audio_basics)
target_compile_definitions(BrockDJ_set_recorder_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_set_recorder_tests PRIVATE cxx_std_23)
add_test(NAME set_recorder COMMAND BrockDJ_set_recorder_tests)

add_executable(BrockDJ_rmx_tests tests/audio/rmx_tests.cpp)
target_include_directories(BrockDJ_rmx_tests PRIVATE src)
target_compile_features(BrockDJ_rmx_tests PRIVATE cxx_std_23)
add_test(NAME rmx COMMAND BrockDJ_rmx_tests)

add_executable(BrockDJ_sampler_audio_tests tests/audio/sampler_audio_tests.cpp
    src/audio/SamplerAudioEngine.cpp src/audio/TimeStretchProcessor.cpp)
target_include_directories(BrockDJ_sampler_audio_tests PRIVATE src)
target_link_libraries(BrockDJ_sampler_audio_tests PRIVATE juce::juce_audio_basics juce::juce_events
    ThirdParty::RubberBand ThirdParty::SignalsmithDSP ThirdParty::SignalsmithStretch)
target_compile_definitions(BrockDJ_sampler_audio_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_sampler_audio_tests PRIVATE cxx_std_23)
add_test(NAME sampler_audio COMMAND BrockDJ_sampler_audio_tests)

add_executable(BrockDJ_deck_audio_graph_tests
    tests/audio/deck_audio_graph_tests.cpp
    src/audio/AudioEngine.cpp
    src/audio/SetRecorder.cpp
    src/audio/SetRecorder.h
    src/audio/SamplerAudioEngine.cpp
    src/audio/SamplerAudioEngine.h
    src/platform/AudioThreadScheduling.cpp
    src/audio/AudioBusMixer.cpp
    src/audio/DeckAudioPipeline.cpp
    src/audio/cache/AudioPageCache.cpp src/audio/cache/CachedPlaybackAudioSource.cpp
    src/audio/RenderModeRouter.cpp src/audio/internal/ScratchResampler.cpp src/audio/internal/HermiteResamplingAudioSource.cpp
    src/deck/scratch/ScratchController.cpp src/deck/scratch/ScratchSession.cpp
    src/audio/TimeStretchProcessor.cpp src/audio/DeckChannelProcessor.cpp
    src/fx/FxProcessor.cpp src/audio/internal/BrickwallLimiter.cpp
)
target_include_directories(BrockDJ_deck_audio_graph_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_deck_audio_graph_tests PRIVATE Qt6::Core Qt6::Gui juce::juce_core juce::juce_data_structures juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_devices juce::juce_dsp juce::juce_events ThirdParty::RubberBand ThirdParty::SignalsmithDSP ThirdParty::SignalsmithStretch)
target_compile_definitions(BrockDJ_deck_audio_graph_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1)
target_compile_features(BrockDJ_deck_audio_graph_tests PRIVATE cxx_std_23)
if(MSVC)
    target_link_options(BrockDJ_deck_audio_graph_tests PRIVATE /STACK:8388608)
endif()
add_test(NAME deck_audio_graph COMMAND BrockDJ_deck_audio_graph_tests)

add_executable(BrockDJ_deck_transport_tests
    tests/deck/deck_transport_tests.cpp
    src/app/ControlClock.cpp
    src/deck/DeckTransport.cpp src/audio/DeckAudioPipeline.cpp
    src/deck/sync/DeckSync.cpp
    src/audio/cache/AudioPageCache.cpp src/audio/cache/CachedPlaybackAudioSource.cpp
    src/audio/RenderModeRouter.cpp src/audio/internal/ScratchResampler.cpp src/audio/internal/HermiteResamplingAudioSource.cpp
    src/deck/scratch/ScratchController.cpp
    src/audio/TimeStretchProcessor.cpp src/audio/DeckChannelProcessor.cpp
    src/fx/FxProcessor.cpp src/audio/internal/BrickwallLimiter.cpp
)
target_include_directories(BrockDJ_deck_transport_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_deck_transport_tests PRIVATE Qt6::Core Qt6::Gui juce::juce_core juce::juce_data_structures juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_devices juce::juce_dsp juce::juce_events ThirdParty::RubberBand ThirdParty::SignalsmithDSP ThirdParty::SignalsmithStretch)
target_compile_definitions(BrockDJ_deck_transport_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1)
target_compile_features(BrockDJ_deck_transport_tests PRIVATE cxx_std_23)
add_test(NAME deck_transport COMMAND BrockDJ_deck_transport_tests)

add_executable(BrockDJ_flx10_jog_routing_tests
    tests/controllers/flx10_jog_routing_tests.cpp)
target_include_directories(BrockDJ_flx10_jog_routing_tests PRIVATE src src/deck)
target_compile_features(BrockDJ_flx10_jog_routing_tests PRIVATE cxx_std_23)
add_test(NAME flx10_jog_routing COMMAND BrockDJ_flx10_jog_routing_tests)

add_executable(BrockDJ_flx10_input_ownership_tests
    tests/controllers/flx10_input_ownership_tests.cpp)
target_include_directories(BrockDJ_flx10_input_ownership_tests PRIVATE src)
target_compile_features(BrockDJ_flx10_input_ownership_tests PRIVATE cxx_std_23)
add_test(NAME flx10_input_ownership COMMAND BrockDJ_flx10_input_ownership_tests)

add_executable(BrockDJ_alsa_midi_line_parser_tests
    tests/controllers/alsa_midi_line_parser_tests.cpp)
target_include_directories(BrockDJ_alsa_midi_line_parser_tests PRIVATE src)
target_link_libraries(BrockDJ_alsa_midi_line_parser_tests PRIVATE Qt6::Core)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(BrockDJ_alsa_midi_line_parser_tests PRIVATE ThirdParty::ALSA)
endif()
target_compile_features(BrockDJ_alsa_midi_line_parser_tests PRIVATE cxx_std_23)
add_test(NAME alsa_midi_line_parser COMMAND BrockDJ_alsa_midi_line_parser_tests)

add_executable(BrockDJ_midi_14bit_accumulator_tests
    tests/controllers/midi_14bit_accumulator_tests.cpp)
target_include_directories(BrockDJ_midi_14bit_accumulator_tests PRIVATE src)
target_compile_features(BrockDJ_midi_14bit_accumulator_tests PRIVATE cxx_std_23)
add_test(NAME midi_14bit_accumulator COMMAND BrockDJ_midi_14bit_accumulator_tests)

add_executable(BrockDJ_midi_feedback_meter_tests
    tests/controllers/midi_feedback_meter_tests.cpp)
target_include_directories(BrockDJ_midi_feedback_meter_tests PRIVATE src)
target_compile_features(BrockDJ_midi_feedback_meter_tests PRIVATE cxx_std_23)
add_test(NAME midi_feedback_meter COMMAND BrockDJ_midi_feedback_meter_tests)

add_executable(BrockDJ_parameter_store_tests
    tests/controllers/parameter_store_tests.cpp
    src/controllers/midi/ParameterStore.h)
target_include_directories(BrockDJ_parameter_store_tests PRIVATE src)
target_link_libraries(BrockDJ_parameter_store_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_parameter_store_tests PRIVATE cxx_std_23)
add_test(NAME parameter_store COMMAND BrockDJ_parameter_store_tests)

add_executable(BrockDJ_flx10_display_protocol_tests
    tests/controllers/flx10_display_protocol_tests.cpp)
target_include_directories(BrockDJ_flx10_display_protocol_tests PRIVATE src)
target_link_libraries(BrockDJ_flx10_display_protocol_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_flx10_display_protocol_tests PRIVATE cxx_std_23)
if(APPLE)
    target_sources(BrockDJ_flx10_display_protocol_tests PRIVATE
        src/controllers/flx10/Flx10MacHidTransport.cpp)
    target_link_libraries(BrockDJ_flx10_display_protocol_tests PRIVATE
        "${BROCKDJ_IOKIT_FRAMEWORK}" "${BROCKDJ_COREFOUNDATION_FRAMEWORK}")
endif()
add_test(NAME flx10_display_protocol COMMAND BrockDJ_flx10_display_protocol_tests)

add_executable(BrockDJ_flx10_beat_fx_tests
    tests/controllers/flx10_beat_fx_tests.cpp
    src/controllers/flx10/Flx10BeatFxDisplay.cpp)
target_include_directories(BrockDJ_flx10_beat_fx_tests PRIVATE src)
target_link_libraries(BrockDJ_flx10_beat_fx_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_flx10_beat_fx_tests PRIVATE cxx_std_23)
add_test(NAME flx10_beat_fx COMMAND BrockDJ_flx10_beat_fx_tests)

add_executable(BrockDJ_sync_coordinator_tests
    tests/deck/sync_coordinator_tests.cpp
    src/deck/sync/DeckSync.cpp)
target_include_directories(BrockDJ_sync_coordinator_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_sync_coordinator_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_sync_coordinator_tests PRIVATE cxx_std_23)
add_test(NAME sync_coordinator COMMAND BrockDJ_sync_coordinator_tests)

add_executable(BrockDJ_control_clock_tests
    tests/app/control_clock_tests.cpp
    src/app/ControlClock.cpp)
target_include_directories(BrockDJ_control_clock_tests PRIVATE src)
target_link_libraries(BrockDJ_control_clock_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_control_clock_tests PRIVATE cxx_std_23)
add_test(NAME control_clock COMMAND BrockDJ_control_clock_tests)

add_executable(BrockDJ_render_pressure_policy_tests
    tests/app/render_pressure_policy_tests.cpp
)
target_include_directories(BrockDJ_render_pressure_policy_tests PRIVATE src)
target_link_libraries(BrockDJ_render_pressure_policy_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_render_pressure_policy_tests PRIVATE cxx_std_23)
add_test(NAME render_pressure_policy COMMAND BrockDJ_render_pressure_policy_tests)

add_executable(BrockDJ_master_bus_tests
    tests/audio/master_bus_tests.cpp
    src/audio/AudioBusMixer.cpp
    src/fx/FxProcessor.cpp
    src/audio/internal/BrickwallLimiter.cpp
)
target_include_directories(BrockDJ_master_bus_tests PRIVATE
    src src/deck)
target_link_libraries(BrockDJ_master_bus_tests PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_events juce::juce_audio_basics
    juce::juce_audio_devices juce::juce_dsp ThirdParty::SignalsmithDSP)
target_compile_definitions(BrockDJ_master_bus_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1)
target_compile_features(BrockDJ_master_bus_tests PRIVATE cxx_std_23)
add_test(NAME master_bus COMMAND BrockDJ_master_bus_tests)

add_executable(BrockDJ_audio_routing_contract_tests
    tests/audio/audio_routing_contract_tests.cpp
    src/audio/AudioBusMixer.cpp
    src/fx/FxProcessor.cpp
    src/audio/internal/BrickwallLimiter.cpp
)
target_include_directories(BrockDJ_audio_routing_contract_tests PRIVATE
    src src/deck)
target_link_libraries(BrockDJ_audio_routing_contract_tests PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_events juce::juce_audio_basics
    juce::juce_audio_devices juce::juce_dsp ThirdParty::SignalsmithDSP)
target_compile_definitions(BrockDJ_audio_routing_contract_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1)
target_compile_features(BrockDJ_audio_routing_contract_tests PRIVATE cxx_std_23)
add_test(NAME audio_routing_contract COMMAND BrockDJ_audio_routing_contract_tests)

add_executable(BrockDJ_signalsmith_dependency_tests
    tests/third_party/signalsmith_dependency_tests.cpp)
target_link_libraries(BrockDJ_signalsmith_dependency_tests PRIVATE
    ThirdParty::SignalsmithDSP
    ThirdParty::SignalsmithStretch)
target_compile_features(BrockDJ_signalsmith_dependency_tests PRIVATE cxx_std_23)
add_test(NAME signalsmith_dependencies COMMAND BrockDJ_signalsmith_dependency_tests)

add_executable(BrockDJ_analysis_lifetime_tests
    tests/analysis/analysis_lifetime_tests.cpp
    src/waveform/WaveformAnalyzer.cpp
    src/waveform/internal/WaveformEnvelopePass.cpp
    src/analysis/internal/AnalysisOrchestrator.cpp
    src/analysis/internal/ElectronicAnalysis.cpp
    src/waveform/WaveformCache.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
    src/analysis/internal/FeatureAnalysis.cpp
    src/analysis/internal/BeatAnalysis.cpp
)
target_include_directories(BrockDJ_analysis_lifetime_tests PRIVATE
    src src/analysis src/domain
)
target_link_libraries(BrockDJ_analysis_lifetime_tests PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_data_structures juce::juce_audio_basics
    juce::juce_audio_formats juce::juce_dsp juce::juce_events
    ThirdParty::KeyFinder
)
target_compile_definitions(BrockDJ_analysis_lifetime_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
    BROCKDJ_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_features(BrockDJ_analysis_lifetime_tests PRIVATE cxx_std_23)
add_test(NAME analysis_lifetime COMMAND BrockDJ_analysis_lifetime_tests)

add_executable(BrockDJ_waveform_pipeline_benchmark
    tests/waveform/waveform_pipeline_benchmark.cpp
    src/audio/cache/AudioPageCache.cpp
    src/audio/cache/CachedPlaybackAudioSource.cpp
    src/waveform/WaveformAnalyzer.cpp
    src/waveform/internal/WaveformEnvelopePass.cpp
    src/analysis/internal/AnalysisOrchestrator.cpp
    src/analysis/internal/ElectronicAnalysis.cpp
    src/waveform/WaveformCache.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
    src/analysis/internal/FeatureAnalysis.cpp
    src/analysis/internal/BeatAnalysis.cpp
)
target_include_directories(BrockDJ_waveform_pipeline_benchmark PRIVATE
    src src/analysis src/domain
)
target_link_libraries(BrockDJ_waveform_pipeline_benchmark PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_data_structures juce::juce_audio_basics
    juce::juce_audio_formats juce::juce_dsp juce::juce_events
    ThirdParty::KeyFinder
)
target_compile_definitions(BrockDJ_waveform_pipeline_benchmark PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_waveform_pipeline_benchmark PRIVATE cxx_std_23)

add_executable(BrockDJ_neutral_waveform_analysis_tests
    tests/waveform/neutral_waveform_analysis_tests.cpp
    src/waveform/internal/WaveformEnvelopePass.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_neutral_waveform_analysis_tests PRIVATE
    src src/analysis src/domain
)
target_link_libraries(BrockDJ_neutral_waveform_analysis_tests PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_data_structures juce::juce_audio_basics
    juce::juce_audio_formats juce::juce_dsp juce::juce_events
)
target_compile_definitions(BrockDJ_neutral_waveform_analysis_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_neutral_waveform_analysis_tests PRIVATE cxx_std_23)
add_test(NAME neutral_waveform_analysis COMMAND BrockDJ_neutral_waveform_analysis_tests)

add_executable(BrockDJ_beat_analysis_tests
    tests/analysis/beat_analysis_tests.cpp
    src/analysis/internal/BeatAnalysis.cpp
)
target_include_directories(BrockDJ_beat_analysis_tests PRIVATE
    src src/analysis src/domain
)
target_link_libraries(BrockDJ_beat_analysis_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_beat_analysis_tests PRIVATE cxx_std_23)
add_test(NAME beat_analysis COMMAND BrockDJ_beat_analysis_tests)

add_executable(BrockDJ_analysis_snapshot_tests
    tests/analysis/analysis_snapshot_tests.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_analysis_snapshot_tests PRIVATE src src/analysis src/domain)
target_link_libraries(BrockDJ_analysis_snapshot_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_analysis_snapshot_tests PRIVATE cxx_std_23)
add_test(NAME analysis_snapshot COMMAND BrockDJ_analysis_snapshot_tests)

add_executable(BrockDJ_library_analysis_manager_tests
    tests/analysis/library_analysis_manager_tests.cpp)
target_include_directories(BrockDJ_library_analysis_manager_tests PRIVATE src)
target_link_libraries(BrockDJ_library_analysis_manager_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_library_analysis_manager_tests PRIVATE cxx_std_23)
add_test(NAME library_analysis_manager COMMAND BrockDJ_library_analysis_manager_tests)

add_executable(BrockDJ_electronic_analysis_tests
    tests/analysis/electronic_analysis_tests.cpp
    src/analysis/internal/FeatureAnalysis.cpp
    src/analysis/internal/ElectronicAnalysis.cpp
    src/analysis/internal/BeatAnalysis.cpp)
target_include_directories(BrockDJ_electronic_analysis_tests PRIVATE src)
target_link_libraries(BrockDJ_electronic_analysis_tests PRIVATE Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_events juce::juce_audio_basics juce::juce_audio_formats juce::juce_dsp)
target_compile_definitions(BrockDJ_electronic_analysis_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_electronic_analysis_tests PRIVATE cxx_std_23)
add_test(NAME electronic_analysis COMMAND BrockDJ_electronic_analysis_tests)

add_executable(BrockDJ_rekordbox_read_only_tests
    tests/library/rekordbox_read_only_tests.cpp
    tests/library/rekordbox_preview_tests.cpp
    tests/library/rekordbox_write_tests.cpp
    tests/library/rekordbox_modern_tests.cpp
    src/library/RekordboxUsbImport.cpp
    src/library/RekordboxXml.cpp)
target_compile_definitions(BrockDJ_rekordbox_read_only_tests PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_library(brockdj_test_devices STATIC
    src/library/devices/EngineLibrary.cpp
    src/library/devices/DeviceLibraryManager.h
    src/library/devices/DeviceLibraryManager.cpp
    src/library/devices/rekordbox/RekordboxTypes.h
    src/library/devices/rekordbox/RekordboxPdbReader.cpp
    src/library/devices/rekordbox/RekordboxAnalysisReader.cpp
    src/library/devices/rekordbox/RekordboxAnalysisWriter.cpp
    src/library/devices/rekordbox/RekordboxLibraryBpmWriter.cpp
    src/library/devices/rekordbox/LocalRbDatabase.cpp
    src/library/devices/rekordbox/RekordboxDeviceSource.h
    src/library/devices/rekordbox/RekordboxDeviceSource.cpp)
target_include_directories(brockdj_test_devices PUBLIC src)
target_link_libraries(brockdj_test_devices PUBLIC Qt6::Sql Qt6::Core ThirdParty::SQLCipher ThirdParty::TagLib)
if(APPLE)
    target_link_libraries(brockdj_test_devices PUBLIC "${BROCKDJ_DISK_ARBITRATION}" "${BROCKDJ_CORE_FOUNDATION}")
elseif(WIN32)
    target_link_libraries(brockdj_test_devices PUBLIC Qt6::Concurrent Setupapi Cfgmgr32)
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(brockdj_test_devices PUBLIC Qt6::DBus)
    target_compile_definitions(brockdj_test_devices PUBLIC
        BROCKDJ_HAS_QT_DBUS=1)
endif()
target_compile_features(brockdj_test_devices PUBLIC cxx_std_23)
target_link_libraries(BrockDJ_rekordbox_read_only_tests PRIVATE brockdj_test_devices)
if(TARGET PkgConfig::SQLCIPHER)
    # The test fixtures call SQLCipher directly to create encrypted databases.
    target_link_libraries(BrockDJ_rekordbox_read_only_tests PRIVATE PkgConfig::SQLCIPHER)
endif()
# SQLCipher fixture code exports sqlite3 symbols. Keep it out of the
# native Engine writer test, which uses the regular SQLite library.
add_executable(BrockDJ_engine_usb_tests tests/library/engine_usb_tests.cpp)
target_link_libraries(BrockDJ_engine_usb_tests PRIVATE brockdj_test_devices brockdj_engine_usb)
add_test(NAME engine_usb COMMAND BrockDJ_engine_usb_tests)
add_test(NAME rekordbox_read_only COMMAND BrockDJ_rekordbox_read_only_tests)

add_executable(BrockDJ_dj_engine_api_contract_tests
    tests/deck/dj_engine_api_contract_tests.cpp)
target_compile_definitions(BrockDJ_dj_engine_api_contract_tests PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(BrockDJ_dj_engine_api_contract_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_dj_engine_api_contract_tests PRIVATE cxx_std_23)
add_test(NAME dj_engine_api_contract COMMAND BrockDJ_dj_engine_api_contract_tests)

if(UNIX)
    add_executable(BrockDJ_posix_signal_tests
        tests/platform/posix_signal_handler_tests.cpp
        src/platform/PosixSignalHandler.h
        src/platform/PosixSignalHandler.cpp
    )
    target_include_directories(BrockDJ_posix_signal_tests PRIVATE src)
    target_link_libraries(BrockDJ_posix_signal_tests PRIVATE Qt6::Core)
    target_compile_features(BrockDJ_posix_signal_tests PRIVATE cxx_std_23)
    add_test(NAME posix_signal_handler COMMAND BrockDJ_posix_signal_tests)
endif()

add_executable(BrockDJ_audio_device_service_tests
    tests/audio/audio_device_service_tests.cpp
    src/audio/device/AudioDeviceService.h
    src/audio/device/AudioDeviceService.cpp
    src/audio/device/AudioDeviceUtils.cpp
)
target_include_directories(BrockDJ_audio_device_service_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_audio_device_service_tests PRIVATE
    Qt6::Core
    juce::juce_core juce::juce_audio_basics juce::juce_audio_devices
)
target_compile_definitions(BrockDJ_audio_device_service_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0
)
target_compile_features(BrockDJ_audio_device_service_tests PRIVATE cxx_std_23)
if(UNIX AND NOT APPLE)
    target_link_libraries(BrockDJ_audio_device_service_tests PRIVATE ThirdParty::ALSA)
    if(TARGET PkgConfig::JACK)
        target_link_libraries(BrockDJ_audio_device_service_tests PRIVATE PkgConfig::JACK)
    endif()
endif()
add_test(NAME audio_device_service COMMAND BrockDJ_audio_device_service_tests)

add_executable(BrockDJ_cue_loop_controller_tests
    tests/deck/deck_cue_loop_controller_tests.cpp
    src/deck/DeckCueLoopController.h
    src/deck/DeckCueLoopController.cpp
)
target_include_directories(BrockDJ_cue_loop_controller_tests PRIVATE src)
target_link_libraries(BrockDJ_cue_loop_controller_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_cue_loop_controller_tests PRIVATE cxx_std_23)
add_test(NAME cue_loop_controller COMMAND BrockDJ_cue_loop_controller_tests)

add_executable(BrockDJ_track_loader_tests
    tests/deck/deck_track_loader_tests.cpp
    src/deck/DeckTrackLoader.h
    src/deck/DeckTrackLoader.cpp
    src/audio/cache/AudioPageCache.cpp
    src/library/CoverArtExtractor.cpp
    src/waveform/WaveformCache.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_track_loader_tests PRIVATE
    src src/domain src/deck src/library
)
target_link_libraries(BrockDJ_track_loader_tests PRIVATE
    Qt6::Core Qt6::Gui
    juce::juce_core juce::juce_data_structures juce::juce_audio_basics
    juce::juce_audio_formats juce::juce_dsp juce::juce_events
    ThirdParty::TagLib
)
target_compile_definitions(BrockDJ_track_loader_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
    BROCKDJ_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_features(BrockDJ_track_loader_tests PRIVATE cxx_std_23)
add_test(NAME track_loader COMMAND BrockDJ_track_loader_tests)

add_custom_target(BrockDJ_immediate_long_track_playback_tests
    DEPENDS BrockDJ_track_loader_tests
)
add_test(NAME immediate_long_track_playback COMMAND BrockDJ_track_loader_tests)

add_executable(BrockDJ_waveform_motion_tests
    tests/waveform/waveform_motion_tests.cpp
)
target_include_directories(BrockDJ_waveform_motion_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_motion_tests PRIVATE cxx_std_23)
add_test(NAME waveform_motion COMMAND BrockDJ_waveform_motion_tests)

add_executable(BrockDJ_progressive_waveform_publication_tests
    tests/waveform/progressive_waveform_publication_tests.cpp
    src/domain/TrackData.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_progressive_waveform_publication_tests PRIVATE src src/domain)
target_link_libraries(BrockDJ_progressive_waveform_publication_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_progressive_waveform_publication_tests PRIVATE cxx_std_23)
add_test(NAME progressive_waveform_publication COMMAND BrockDJ_progressive_waveform_publication_tests)

add_executable(BrockDJ_waveform_cache_repair_tests
    tests/waveform/waveform_cache_repair_tests.cpp
    src/waveform/WaveformCache.cpp
    src/waveform/WaveformAggregator.cpp
    src/waveform/WaveformLineStore.cpp
    src/domain/TrackData.cpp
)
target_include_directories(BrockDJ_waveform_cache_repair_tests PRIVATE src src/domain)
target_link_libraries(BrockDJ_waveform_cache_repair_tests PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(BrockDJ_waveform_cache_repair_tests PRIVATE cxx_std_23)
add_test(NAME waveform_cache_repair COMMAND BrockDJ_waveform_cache_repair_tests)

add_executable(BrockDJ_waveform_line_store_tests
    tests/waveform/waveform_line_store_tests.cpp
    src/waveform/WaveformAggregator.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_waveform_line_store_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_line_store_tests PRIVATE cxx_std_23)
add_test(NAME waveform_line_store COMMAND BrockDJ_waveform_line_store_tests)

add_executable(BrockDJ_waveform_aggregator_tests
    tests/waveform/waveform_aggregator_tests.cpp
    src/waveform/WaveformAggregator.cpp
    src/waveform/WaveformLineStore.cpp
)
target_link_libraries(BrockDJ_waveform_aggregator_tests PRIVATE Qt6::Core Qt6::Gui)
target_include_directories(BrockDJ_waveform_aggregator_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_aggregator_tests PRIVATE cxx_std_23)
add_test(NAME waveform_aggregator COMMAND BrockDJ_waveform_aggregator_tests)

add_executable(BrockDJ_waveform_line_chunk_tests
    tests/waveform/waveform_line_chunk_tests.cpp
)
target_include_directories(BrockDJ_waveform_line_chunk_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_line_chunk_tests PRIVATE cxx_std_23)
add_test(NAME waveform_line_chunk COMMAND BrockDJ_waveform_line_chunk_tests)

add_executable(BrockDJ_waveform_line_render_tests
    tests/waveform/waveform_line_render_tests.cpp
    src/waveform/WaveformLineStore.cpp
)
target_include_directories(BrockDJ_waveform_line_render_tests PRIVATE src)
target_compile_features(BrockDJ_waveform_line_render_tests PRIVATE cxx_std_23)
add_test(NAME waveform_line_render COMMAND BrockDJ_waveform_line_render_tests)

add_executable(BrockDJ_audio_page_cache_tests
    tests/audio/audio_page_cache_tests.cpp
    src/audio/cache/AudioCacheTypes.h
    src/audio/cache/AudioPageCache.h
    src/audio/cache/AudioPageCache.cpp
)
target_include_directories(BrockDJ_audio_page_cache_tests PRIVATE src)
target_link_libraries(BrockDJ_audio_page_cache_tests PRIVATE
    Qt6::Core juce::juce_core juce::juce_audio_basics juce::juce_audio_formats
)
target_compile_definitions(BrockDJ_audio_page_cache_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_audio_page_cache_tests PRIVATE cxx_std_23)
add_test(NAME audio_page_cache COMMAND BrockDJ_audio_page_cache_tests)

add_executable(BrockDJ_audio_cache_stress
    tests/audio/audio_cache_stress.cpp
    src/audio/cache/AudioPageCache.cpp
    src/audio/internal/ScratchResampler.cpp
)
target_include_directories(BrockDJ_audio_cache_stress PRIVATE src)
target_link_libraries(BrockDJ_audio_cache_stress PRIVATE
    Qt6::Core juce::juce_core juce::juce_audio_basics juce::juce_audio_formats
)
target_compile_definitions(BrockDJ_audio_cache_stress PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_audio_cache_stress PRIVATE cxx_std_23)

add_executable(BrockDJ_scratch_cache_tests
    tests/audio/scratch_cache_tests.cpp
    src/audio/cache/AudioPageCache.cpp
    src/audio/internal/ScratchResampler.cpp
)
target_include_directories(BrockDJ_scratch_cache_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_scratch_cache_tests PRIVATE
    Qt6::Core juce::juce_core juce::juce_audio_basics juce::juce_audio_formats
)
target_compile_definitions(BrockDJ_scratch_cache_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_scratch_cache_tests PRIVATE cxx_std_23)
add_test(NAME scratch_cache COMMAND BrockDJ_scratch_cache_tests)

add_executable(BrockDJ_scratch_motion_tests
    tests/audio/scratch_motion_tests.cpp
    src/audio/cache/AudioPageCache.cpp
    src/audio/internal/ScratchResampler.cpp
    src/deck/scratch/ScratchController.cpp
)
target_include_directories(BrockDJ_scratch_motion_tests PRIVATE src src/deck)
target_link_libraries(BrockDJ_scratch_motion_tests PRIVATE
    Qt6::Core juce::juce_core juce::juce_audio_basics juce::juce_audio_formats
)
target_compile_definitions(BrockDJ_scratch_motion_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_scratch_motion_tests PRIVATE cxx_std_23)
add_test(NAME scratch_motion COMMAND BrockDJ_scratch_motion_tests)

add_executable(BrockDJ_cached_playback_tests
    tests/audio/cached_playback_tests.cpp
    src/audio/cache/AudioPageCache.cpp
    src/audio/cache/CachedPlaybackAudioSource.cpp
)
target_include_directories(BrockDJ_cached_playback_tests PRIVATE src)
target_link_libraries(BrockDJ_cached_playback_tests PRIVATE
    Qt6::Core juce::juce_core juce::juce_audio_basics juce::juce_audio_formats
)
target_compile_definitions(BrockDJ_cached_playback_tests PRIVATE
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1
)
target_compile_features(BrockDJ_cached_playback_tests PRIVATE cxx_std_23)
add_test(NAME cached_playback COMMAND BrockDJ_cached_playback_tests)
add_test(NAME overview_seek_cache COMMAND BrockDJ_cached_playback_tests --overview-seek)

add_executable(BrockDJ_time_stretch_tests
    tests/audio/time_stretch_tests.cpp
    src/audio/TimeStretchProcessor.cpp
)
target_include_directories(BrockDJ_time_stretch_tests PRIVATE src)
target_link_libraries(BrockDJ_time_stretch_tests PRIVATE
    juce::juce_core juce::juce_audio_basics ThirdParty::RubberBand ThirdParty::SignalsmithStretch
)
target_compile_definitions(BrockDJ_time_stretch_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_time_stretch_tests PRIVATE cxx_std_23)
add_test(NAME time_stretch COMMAND BrockDJ_time_stretch_tests)
add_test(NAME streaming_seed_catchup COMMAND BrockDJ_time_stretch_tests)
set_tests_properties(streaming_seed_catchup PROPERTIES
    ENVIRONMENT "BROCKDJ_STREAMING_SEED_ONLY=1"
    TIMEOUT 40)

add_executable(BrockDJ_database_worker_tests
    tests/library/database_worker_tests.cpp
    src/library/persistence/DatabaseWorker.cpp)
target_include_directories(BrockDJ_database_worker_tests PRIVATE src)
target_link_libraries(BrockDJ_database_worker_tests PRIVATE Qt6::Core Qt6::Sql)
target_compile_features(BrockDJ_database_worker_tests PRIVATE cxx_std_23)
add_test(NAME database_worker COMMAND BrockDJ_database_worker_tests)

add_executable(BrockDJ_library_search_tests
    tests/library/library_search_tests.cpp
    src/library/LibrarySearchQuery.cpp
    src/library/CollectionHealth.cpp)
target_include_directories(BrockDJ_library_search_tests PRIVATE src)
target_link_libraries(BrockDJ_library_search_tests PRIVATE Qt6::Core Qt6::Sql)
target_compile_features(BrockDJ_library_search_tests PRIVATE cxx_std_23)
add_test(NAME library_search COMMAND BrockDJ_library_search_tests)

add_executable(BrockDJ_track_metadata_edit_tests
    tests/library/track_metadata_edit_tests.cpp
    src/library/TrackMetadataEdit.cpp)
target_include_directories(BrockDJ_track_metadata_edit_tests PRIVATE src)
target_link_libraries(BrockDJ_track_metadata_edit_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Sql)
target_compile_features(BrockDJ_track_metadata_edit_tests PRIVATE cxx_std_23)
add_test(NAME track_metadata_edit COMMAND BrockDJ_track_metadata_edit_tests)

add_executable(BrockDJ_folder_sync_plan_tests
    tests/library/folder_sync_plan_tests.cpp
    src/library/FolderSyncPlan.cpp)
target_include_directories(BrockDJ_folder_sync_plan_tests PRIVATE src)
target_link_libraries(BrockDJ_folder_sync_plan_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_folder_sync_plan_tests PRIVATE cxx_std_23)
add_test(NAME folder_sync_plan COMMAND BrockDJ_folder_sync_plan_tests)

add_executable(BrockDJ_rekordbox_xml_tests
    tests/library/rekordbox_xml_tests.cpp
    src/library/RekordboxXml.cpp)
target_include_directories(BrockDJ_rekordbox_xml_tests PRIVATE src)
target_link_libraries(BrockDJ_rekordbox_xml_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_rekordbox_xml_tests PRIVATE cxx_std_23)
add_test(NAME rekordbox_xml COMMAND BrockDJ_rekordbox_xml_tests)

add_executable(BrockDJ_loudness_meter_tests
    tests/audio/loudness_meter_tests.cpp)
target_include_directories(BrockDJ_loudness_meter_tests PRIVATE src)
target_compile_features(BrockDJ_loudness_meter_tests PRIVATE cxx_std_23)
add_test(NAME loudness_meter COMMAND BrockDJ_loudness_meter_tests)

add_executable(BrockDJ_automix_planner_tests
    tests/deck/automix_planner_tests.cpp
    src/deck/automix/AutomixPlanner.cpp)
target_include_directories(BrockDJ_automix_planner_tests PRIVATE src)
target_compile_features(BrockDJ_automix_planner_tests PRIVATE cxx_std_23)
add_test(NAME automix_planner COMMAND BrockDJ_automix_planner_tests)

add_executable(BrockDJ_midi_clock_tests
    tests/controllers/midi_clock_tests.cpp)
target_include_directories(BrockDJ_midi_clock_tests PRIVATE src)
target_compile_features(BrockDJ_midi_clock_tests PRIVATE cxx_std_23)
add_test(NAME midi_clock COMMAND BrockDJ_midi_clock_tests)

add_executable(BrockDJ_mix_tracklist_tests
    tests/audio/mix_tracklist_tests.cpp)
target_include_directories(BrockDJ_mix_tracklist_tests PRIVATE src)
target_compile_features(BrockDJ_mix_tracklist_tests PRIVATE cxx_std_23)
add_test(NAME mix_tracklist COMMAND BrockDJ_mix_tracklist_tests)

add_executable(BrockDJ_phrase_counter_tests
    tests/deck/phrase_counter_tests.cpp)
target_include_directories(BrockDJ_phrase_counter_tests PRIVATE src)
target_compile_features(BrockDJ_phrase_counter_tests PRIVATE cxx_std_23)
add_test(NAME phrase_counter COMMAND BrockDJ_phrase_counter_tests)

add_executable(BrockDJ_stem_core_tests
    tests/stems/stem_core_tests.cpp
    src/stems/StemSeparationService.cpp)
target_include_directories(BrockDJ_stem_core_tests PRIVATE src)
target_link_libraries(BrockDJ_stem_core_tests PRIVATE
    juce::juce_core juce::juce_audio_basics juce::juce_audio_formats)
target_compile_definitions(BrockDJ_stem_core_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_stem_core_tests PRIVATE cxx_std_23)
if(BROCKDJ_HAS_ONNXRUNTIME AND BROCKDJ_ENABLE_STEMS)
    target_sources(BrockDJ_stem_core_tests PRIVATE src/stems/StemInference.cpp)
    brockdj_link_onnxruntime(BrockDJ_stem_core_tests)
    target_compile_definitions(BrockDJ_stem_core_tests PRIVATE BROCKDJ_HAS_ONNXRUNTIME=1)
endif()
add_test(NAME stem_core COMMAND BrockDJ_stem_core_tests)
if(BROCKDJ_HAS_ONNXRUNTIME AND BROCKDJ_ENABLE_STEMS)
    add_test(NAME stem_real_model COMMAND BrockDJ_stem_core_tests --real-model)
    set_tests_properties(stem_real_model PROPERTIES TIMEOUT 360)
    if(NOT BROCKDJ_REQUIRE_STEMS)
        set_tests_properties(stem_real_model PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()

add_executable(BrockDJ_structure_fusion_tests
    tests/analysis/structure_fusion_tests.cpp
    src/analysis/internal/StructureFusion.cpp
    src/analysis/internal/VocalActivity.cpp
    src/stems/StemSeparationService.cpp)
target_include_directories(BrockDJ_structure_fusion_tests PRIVATE src)
target_link_libraries(BrockDJ_structure_fusion_tests PRIVATE
    Qt6::Core Qt6::Gui juce::juce_core juce::juce_audio_basics juce::juce_audio_formats)
target_compile_definitions(BrockDJ_structure_fusion_tests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_compile_features(BrockDJ_structure_fusion_tests PRIVATE cxx_std_23)
add_test(NAME structure_fusion COMMAND BrockDJ_structure_fusion_tests)

add_executable(BrockDJ_key_sync_tests
    tests/deck/key_sync_tests.cpp)
target_include_directories(BrockDJ_key_sync_tests PRIVATE src)
target_compile_features(BrockDJ_key_sync_tests PRIVATE cxx_std_23)
add_test(NAME key_sync COMMAND BrockDJ_key_sync_tests)

add_executable(BrockDJ_song_structure_tests
    tests/analysis/song_structure_tests.cpp)
target_include_directories(BrockDJ_song_structure_tests PRIVATE src)
target_compile_features(BrockDJ_song_structure_tests PRIVATE cxx_std_23)
add_test(NAME song_structure COMMAND BrockDJ_song_structure_tests)

add_executable(BrockDJ_phrase_layout_tests
    tests/analysis/phrase_layout_tests.cpp)
target_include_directories(BrockDJ_phrase_layout_tests PRIVATE src)
target_compile_features(BrockDJ_phrase_layout_tests PRIVATE cxx_std_23)
add_test(NAME phrase_layout COMMAND BrockDJ_phrase_layout_tests)

add_executable(BrockDJ_playlist_files_tests
    tests/library/playlist_files_tests.cpp
    src/library/PlaylistFiles.cpp)
target_include_directories(BrockDJ_playlist_files_tests PRIVATE src)
target_link_libraries(BrockDJ_playlist_files_tests PRIVATE Qt6::Core)
target_compile_features(BrockDJ_playlist_files_tests PRIVATE cxx_std_23)
add_test(NAME playlist_files COMMAND BrockDJ_playlist_files_tests)

add_executable(BrockDJ_media_io_scheduler_tests
    tests/library/media_io_scheduler_tests.cpp
    src/library/LibraryCoverService.h
    src/library/LibraryCoverService.cpp
    src/library/MediaIoScheduler.cpp
    src/library/CoverArtExtractor.cpp)
target_include_directories(BrockDJ_media_io_scheduler_tests PRIVATE src)
target_link_libraries(BrockDJ_media_io_scheduler_tests PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick ThirdParty::TagLib)
target_compile_features(BrockDJ_media_io_scheduler_tests PRIVATE cxx_std_23)
add_test(NAME media_io_scheduler COMMAND BrockDJ_media_io_scheduler_tests)

add_executable(BrockDJ_audio_thread_scheduling_tests
    tests/platform/audio_thread_scheduling_tests.cpp
    src/platform/AudioThreadScheduling.cpp)
target_include_directories(BrockDJ_audio_thread_scheduling_tests PRIVATE src)
target_compile_features(BrockDJ_audio_thread_scheduling_tests PRIVATE cxx_std_23)
add_test(NAME audio_thread_scheduling COMMAND BrockDJ_audio_thread_scheduling_tests)

# Tests and benchmarks that compile the production reader consumers.
foreach(_target IN ITEMS
        BrockDJ_deck_audio_graph_tests
        BrockDJ_deck_transport_tests
        BrockDJ_waveform_pipeline_benchmark
        BrockDJ_track_loader_tests
        BrockDJ_audio_page_cache_tests
        BrockDJ_audio_cache_stress
        BrockDJ_scratch_cache_tests
        BrockDJ_scratch_motion_tests
        BrockDJ_cached_playback_tests
        BrockDJ_stem_core_tests
        BrockDJ_structure_fusion_tests)
    target_link_libraries(${_target} PRIVATE brockdj_audio_formats)
endforeach()

# Every BrockDJ executable uses the same portable language baseline and an
# explicit native thread dependency. This avoids relying on Qt/JUCE to provide
# pthread flags transitively and keeps MSVC, AppleClang, GCC and Clang aligned.
set(_brockdj_executable_targets
    BrockDJ_ui_scale_tests
    BrockDJ_waveform_zoom_tests
    BrockDJ_ui_layout_tests
    BrockDJ_qml_component_tests
    BrockDJ_waveform_render_stability_tests
    BrockDJ_waveform_render_tile_tests
    BrockDJ_waveform_visual_style_tests
    BrockDJ_smoke_tests
    BrockDJ_mixer_dsp_tests
    BrockDJ_deck_audio_graph_tests
    BrockDJ_deck_transport_tests
    BrockDJ_flx10_jog_routing_tests
    BrockDJ_flx10_input_ownership_tests
    BrockDJ_midi_feedback_meter_tests
    BrockDJ_sync_coordinator_tests
    BrockDJ_control_clock_tests
    BrockDJ_master_bus_tests
    BrockDJ_set_recorder_tests
    BrockDJ_sampler_audio_tests
    BrockDJ_song_request_tests
    BrockDJ_song_matcher_tests
    BrockDJ_signalsmith_dependency_tests
    BrockDJ_analysis_lifetime_tests
    BrockDJ_electronic_analysis_tests
    BrockDJ_analysis_snapshot_tests
    BrockDJ_library_analysis_manager_tests
    BrockDJ_dj_engine_api_contract_tests
    BrockDJ_audio_device_service_tests
    BrockDJ_cue_loop_controller_tests
    BrockDJ_track_loader_tests
    BrockDJ_waveform_motion_tests
    BrockDJ_progressive_waveform_publication_tests
    BrockDJ_waveform_cache_repair_tests
    BrockDJ_waveform_line_store_tests
    BrockDJ_waveform_aggregator_tests
    BrockDJ_waveform_line_chunk_tests
    BrockDJ_waveform_line_render_tests
    BrockDJ_audio_page_cache_tests
    BrockDJ_scratch_cache_tests
    BrockDJ_scratch_motion_tests
    BrockDJ_cached_playback_tests
    BrockDJ_time_stretch_tests
    BrockDJ_database_worker_tests
    BrockDJ_library_search_tests
    BrockDJ_track_metadata_edit_tests
    BrockDJ_folder_sync_plan_tests
    BrockDJ_rekordbox_xml_tests
    BrockDJ_loudness_meter_tests
    BrockDJ_automix_planner_tests
    BrockDJ_midi_clock_tests
    BrockDJ_stem_core_tests
    BrockDJ_structure_fusion_tests
    BrockDJ_playlist_files_tests
    BrockDJ_media_io_scheduler_tests
    BrockDJ_audio_thread_scheduling_tests
)
if(TARGET BrockDJ_posix_signal_tests)
    list(APPEND _brockdj_executable_targets BrockDJ_posix_signal_tests)
endif()
foreach(_target IN LISTS _brockdj_executable_targets)
    target_link_libraries(${_target} PRIVATE Threads::Threads)
endforeach()

set_tests_properties(qml_component rekordbox_read_only engine_usb stem_core PROPERTIES LABELS preflight)
set(_brockdj_preflight_targets
    BrockDJ_qml_component_tests BrockDJ_rekordbox_read_only_tests BrockDJ_engine_usb_tests BrockDJ_stem_core_tests)
if(NOT BROCKDJ_TESTS_ONLY)
    set_tests_properties(ci_runtime_smoke startup_close_smoke startup_dual_screen_smoke startup_early_close_smoke
        PROPERTIES LABELS preflight)
    list(APPEND _brockdj_preflight_targets BrockDJ)
endif()
add_custom_target(check-preflight
    COMMAND "${CMAKE_COMMAND}" -E env QT_QPA_PLATFORM=offscreen
        "${CMAKE_CTEST_COMMAND}" --output-on-failure --no-tests=error -C "$<CONFIG>" -L "^preflight$"
    DEPENDS ${_brockdj_preflight_targets}
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    USES_TERMINAL
    VERBATIM)
endif()

# The application always uses worker threads, independently of whether tests
# are enabled for the current build tree.
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)

include(GNUInstallDirs)
if(APPLE)
    install(TARGETS ${PROJECT_NAME} BUNDLE DESTINATION .)
else()
    install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BROCKDJ_HAS_BEAT_THIS)
    if(APPLE)
        set(_beat_install_dir "BrockDJ.app/Contents/Resources/models/beat_this")
    elseif(WIN32)
        set(_beat_install_dir "${CMAKE_INSTALL_BINDIR}/models/beat_this")
    else()
        set(_beat_install_dir "${CMAKE_INSTALL_DATADIR}/brockdj/models/beat_this")
    endif()
    install(FILES "${_beat_this_model}"
        "${CMAKE_SOURCE_DIR}/assets/models/beat_this/manifest.json"
        "${CMAKE_SOURCE_DIR}/assets/models/beat_this/LICENSE"
        DESTINATION "${_beat_install_dir}")
endif()
