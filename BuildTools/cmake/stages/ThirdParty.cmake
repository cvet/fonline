cmake_minimum_required(VERSION 3.22)

# Add bundled libraries and extend through AddStageHook(ThirdParty Pre|Post <macro-name>)

# Install find_package interception before AddSubdirectory so vendored trees cannot probe the host unexpectedly.
# Projects must register every allowed or redirected package handler first

# Allow baseline host build tools and system metadata: threads, Python, Perl, pkg-config, and Git
RegisterFindPackageHandler(Threads   PassThroughFindPackage)
RegisterFindPackageHandler(Python3   PassThroughFindPackage)
RegisterFindPackageHandler(Perl      PassThroughFindPackage)
RegisterFindPackageHandler(PkgConfig PassThroughFindPackage)
RegisterFindPackageHandler(Git       PassThroughFindPackage)
# Allow vendored libraries' own Find modules through CMAKE_MODULE_PATH
RegisterFindPackageHandler(Utf8Proc  PassThroughFindPackage)

# Host runtime libraries deliberately used through SDL3 and engine code
if(FO_LINUX)
	# X11 for display, OpenGL for rendering, ALSA for audio backend.
	# FindX11 also probes Freetype and Fontconfig for Xft support
	RegisterFindPackageHandler(X11        PassThroughFindPackage)
	RegisterFindPackageHandler(Freetype   PassThroughFindPackage)
	RegisterFindPackageHandler(Fontconfig PassThroughFindPackage)
	RegisterFindPackageHandler(OpenGL     PassThroughFindPackage)
	RegisterFindPackageHandler(ALSA       PassThroughFindPackage)
endif()
if(FO_MAC)
	# OpenGL framework on macOS (Init.cmake also probes it via RequirePackage,
	# but SDL3 in ThirdParty re-probes from inside the interceptor scope)
	RegisterFindPackageHandler(OpenGL PassThroughFindPackage)
endif()

# Report unbundled optional probes as missing instead of satisfying them from the host
RegisterFindPackageHandler(LibUSB              NotFoundFindPackage)
RegisterFindPackageHandler(SdlAndroidPlatform  NotFoundFindPackage)
RegisterFindPackageHandler(Java                NotFoundFindPackage)
# glslang probe:
RegisterFindPackageHandler(SPIRV-Tools-opt     NotFoundFindPackage)
# Tracy probe:
RegisterFindPackageHandler(rocprofiler-sdk     NotFoundFindPackage)

macro(find_package _fo_pkg_name)
	if(DEFINED _FO_FIND_PKG_HANDLER_${_fo_pkg_name})
		cmake_language(CALL "${_FO_FIND_PKG_HANDLER_${_fo_pkg_name}}" "${_fo_pkg_name}" ${ARGN})
	else()
		AbortMessage("find_package(${_fo_pkg_name}) blocked: no handler registered. Every find_package() must route through the project registry — call RegisterFindPackageHandler(${_fo_pkg_name} <macro>) before any third-party AddSubdirectory().")
	endif()
endmacro()

# Third-party libs
StatusMessage("Third-party libs:")

# Rpmalloc
SetValue(expr_AllocatorStatistics $<OR:${expr_DebugBuild},${expr_TracyEnabled},$<BOOL:${FO_MEMORY_DIAGNOSTICS}>>)
AddCompileDefinitionsList(FO_ALLOCATOR_STATISTICS=${expr_AllocatorStatistics})
if(NOT FO_DISABLE_RPMALLOC AND (FO_WINDOWS OR FO_LINUX OR FO_MAC OR FO_IOS OR FO_ANDROID))
    SetValue(FO_RPMALLOC_DIR "${FO_ENGINE_ROOT}/ThirdParty/rpmalloc")
    SetValue(FO_RPMALLOC_SOURCE
        "${FO_RPMALLOC_DIR}/rpmalloc/rpmalloc.c"
        "${FO_RPMALLOC_DIR}/rpmalloc/rpmalloc.h"
        "${FO_RPMALLOC_DIR}/rpmalloc/rpnew.h")
    AddStaticThirdPartyLibrary(rpmalloc
        SOURCE_LIST FO_RPMALLOC_SOURCE
        APPEND_TO FO_ESSENTIALS_LIBS
        INCLUDE_DIRS "${FO_RPMALLOC_DIR}/rpmalloc")
    AddCompileDefinitionsList(FO_HAVE_RPMALLOC=${expr_RpmallocEnabled})
    # The engine routes all allocation through its own global operator new/delete
    # overrides in MemorySystem.cpp; rpmalloc must not emit its malloc/operator
    # replacements (ENABLE_OVERRIDE defaults to 1 since rpmalloc 2.0).
    TargetCompileDefinitions(rpmalloc PRIVATE ENABLE_OVERRIDE=0)
    if(FO_UNIT_TESTS OR FO_CODE_COVERAGE)
        TargetCompileDefinitions(rpmalloc PRIVATE RPMALLOC_ENABLE_TESTS=1)
    endif()
    TargetCompileDefinitions(rpmalloc PRIVATE "$<$<PLATFORM_ID:Linux>:_GNU_SOURCE>")
    TargetCompileDefinitions(rpmalloc PRIVATE $<${expr_AllocatorStatistics}:ENABLE_STATISTICS=1>)
    # rpmalloc.c uses <stdatomic.h> unconditionally; MSVC compiles C sources without C11 by
    # default and keeps C atomics behind an extra switch (still experimental as of VS 17.14).
    SetTargetProperty(rpmalloc C_STANDARD 11)
    TargetCompileOptions(rpmalloc PRIVATE "$<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:MSVC>>:/experimental:c11atomics>")
else()
    AddCompileDefinitionsList(FO_HAVE_RPMALLOC=0)
endif()

# SDL
StatusMessage("+ SDL")
SetValue(FO_SDL_DIR "${FO_ENGINE_ROOT}/ThirdParty/SDL")
SetCacheValues(
    SDL_TEST_LIBRARY OFF
    SDL_UNIX_CONSOLE_BUILD ${FO_HEADLESS_ONLY})
AddSubdirectory("${FO_SDL_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
AddSystemIncludeDirectories("${FO_SDL_DIR}/include")
AppendList(FO_RENDER_LIBS SDL3-static)
DisableLibWarnings(SDL3-static)

# Tracy profiler
StatusMessage("+ Tracy")
SetValue(FO_TRACY_DIR "${FO_ENGINE_ROOT}/ThirdParty/tracy")
AddCompileDefinitionsList(
    $<${expr_TracyEnabled}:TRACY_ENABLE>
    $<${expr_TracyOnDemand}:TRACY_ON_DEMAND>
    FO_TRACE_ENABLED=${expr_TracyEnabled})

# Zone categories are the FO_TRACE_COLOR_* lines of BasicCore.h and opt-in ones its FO_TRACE_OPT_IN_* lines.
# FO_TRACE_CATEGORIES keeps the listed ones (every zone category when none is listed), adds a '+' prefixed one to that set
# and drops a '-' prefixed one; the result goes to a header only Tracy builds include, not to the command line
SetValue(traceCategoryListFile "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/Source/Essentials/BasicCore.h")
FileReadStrings("${traceCategoryListFile}" traceColorLines REGEX "^#define FO_TRACE_COLOR_[A-Za-z]+ ")
FileReadStrings("${traceCategoryListFile}" traceOptInLines REGEX "^#define FO_TRACE_OPT_IN_[A-Za-z]+ ")
# An edited category list must reach the validation and the generated header without a manual reconfigure
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${traceCategoryListFile}")
SetValue(traceZoneCategories "")
SetValue(traceOptInCategories "")

foreach(traceColorLine ${traceColorLines})
    StringRegexMatch("^#define FO_TRACE_COLOR_([A-Za-z]+) " traceCategoryMatch "${traceColorLine}")
    AppendList(traceZoneCategories ${CMAKE_MATCH_1})
endforeach()

foreach(traceOptInLine ${traceOptInLines})
    StringRegexMatch("^#define FO_TRACE_OPT_IN_([A-Za-z]+) " traceCategoryMatch "${traceOptInLine}")
    AppendList(traceOptInCategories ${CMAKE_MATCH_1})
endforeach()

if(NOT traceZoneCategories)
    AbortMessage("No profiling zone categories declared in BasicCore.h")
endif()

SetValue(traceCategories ${traceZoneCategories} ${traceOptInCategories})

StringReplace("," ";" traceSelection "${FO_TRACE_CATEGORIES}")
StringReplace(" " ";" traceSelection "${traceSelection}")
SetValue(traceIncluded "")
SetValue(traceAdded "")
SetValue(traceExcluded "")

foreach(traceToken ${traceSelection})
    StringRegexMatch("^([-+]?)(.*)$" traceTokenMatch "${traceToken}")
    SetValue(traceTokenPrefix "${CMAKE_MATCH_1}")
    SetValue(traceTokenCategory "${CMAKE_MATCH_2}")
    ListFind(traceCategories "${traceTokenCategory}" traceCategoryIndex)

    if(traceCategoryIndex EQUAL -1)
        StringReplace(";" ", " traceKnownCategories "${traceCategories}")
        AbortMessage("Unknown profiling category '${traceTokenCategory}' in FO_TRACE_CATEGORIES (known: ${traceKnownCategories})")
    endif()

    if(traceTokenPrefix STREQUAL "-")
        AppendList(traceExcluded ${traceTokenCategory})
    elseif(traceTokenPrefix STREQUAL "+")
        AppendList(traceAdded ${traceTokenCategory})
    else()
        AppendList(traceIncluded ${traceTokenCategory})
    endif()
endforeach()

if(NOT traceIncluded)
    SetValue(traceIncluded ${traceZoneCategories})
endif()

AppendList(traceIncluded ${traceAdded})

SetValue(traceEnabledCategories "")
SetValue(traceHeaderContent "// Generated from FO_TRACE_CATEGORIES by ThirdParty.cmake\n\n#pragma once\n\n")

foreach(traceCategory ${traceCategories})
    ListFind(traceIncluded "${traceCategory}" traceIncludedIndex)
    ListFind(traceExcluded "${traceCategory}" traceExcludedIndex)

    if(NOT traceIncludedIndex EQUAL -1 AND traceExcludedIndex EQUAL -1)
        SetValue(traceHeaderContent "${traceHeaderContent}#define FO_TRACE_CATEGORY_${traceCategory} 1\n")
        AppendList(traceEnabledCategories ${traceCategory})
    else()
        SetValue(traceHeaderContent "${traceHeaderContent}#define FO_TRACE_CATEGORY_${traceCategory} 0\n")
    endif()
endforeach()

# Rewritten only on a change, so an unchanged selection keeps Tracy objects up to date
SetValue(traceHeaderPath "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/TraceCategories.gen.h")
SetValue(previousTraceHeaderContent "")

if(EXISTS "${traceHeaderPath}")
    file(READ "${traceHeaderPath}" previousTraceHeaderContent)
endif()

if(NOT traceHeaderContent STREQUAL previousTraceHeaderContent)
    FileWrite("${traceHeaderPath}" "${traceHeaderContent}")
endif()

if(NOT traceEnabledCategories)
    SetValue(traceEnabledCategories "none")
endif()

StringReplace(";" " " traceEnabledCategories "${traceEnabledCategories}")
StatusMessage("Profiling categories: ${traceEnabledCategories}")

SetCacheValues(TRACY_STATIC ON)
AddSubdirectory("${FO_TRACY_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
AddSystemIncludeDirectories("${FO_TRACY_DIR}/public")
AppendList(FO_ESSENTIALS_LIBS TracyClient)
DisableLibWarnings(TracyClient)

# Zlib
StatusMessage("+ Zlib")
SetValue(FO_ZLIB_DIR "${FO_ENGINE_ROOT}/ThirdParty/zlib")
# Tests and packaging files are pruned from the vendored copy
SetCacheValues(
    ZLIB_BUILD_TESTING OFF
    ZLIB_BUILD_SHARED OFF
    ZLIB_INSTALL OFF)
AddSubdirectory("${FO_ZLIB_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
AddSystemIncludeDirectories("${FO_ZLIB_DIR}" "${FO_ZLIB_DIR}/contrib" "${CMAKE_CURRENT_BINARY_DIR}/${FO_ZLIB_DIR}")
SetValue(FO_ZLIB_CONTRIB_SOURCE
    "${FO_ZLIB_DIR}/contrib/minizip/unzip.c"
    "${FO_ZLIB_DIR}/contrib/minizip/unzip.h"
    "${FO_ZLIB_DIR}/contrib/minizip/ioapi.c"
    "${FO_ZLIB_DIR}/contrib/minizip/ioapi.h")
AddStaticThirdPartyLibrary(zlibcontrib
    SOURCE_LIST FO_ZLIB_CONTRIB_SOURCE)
AppendList(FO_ESSENTIALS_LIBS zlibstatic zlibcontrib)
DisableLibWarnings(zlibstatic zlibcontrib)
SetCacheValues(
    ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ZLIB_DIR}"
    ZLIB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ZLIB_DIR}"
    ZLIB_LIBRARY "zlibstatic")
SetCacheValues(ZLIB_USE_STATIC_LIBS ON)

# Use IMPORTED INTERFACE so third-party try_compile projects can see the ZLIB target
SetValue(FO_ZLIB_INCLUDE_DIR_ABS "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ZLIB_DIR}")
SetValue(FO_ZLIB_BINARY_DIR_ABS  "${CMAKE_CURRENT_BINARY_DIR}/${FO_ZLIB_DIR}")
add_library(ZLIB::ZLIB INTERFACE IMPORTED GLOBAL)
set_target_properties(ZLIB::ZLIB PROPERTIES
    INTERFACE_LINK_LIBRARIES zlibstatic
    INTERFACE_INCLUDE_DIRECTORIES "${FO_ZLIB_INCLUDE_DIR_ABS};${FO_ZLIB_BINARY_DIR_ABS}")

# Capture absolute paths before handler expansion changes CMAKE_CURRENT_SOURCE_DIR
macro(_FoEngineHandleZlibFindPackage _fo_zlib_pkg)
    set(ZLIB_FOUND TRUE)
    set(ZLIB_LIBRARY zlibstatic)
    set(ZLIB_LIBRARIES ZLIB::ZLIB)
    set(ZLIB_INCLUDE_DIR "${FO_ZLIB_INCLUDE_DIR_ABS}")
    set(ZLIB_INCLUDE_DIRS "${FO_ZLIB_INCLUDE_DIR_ABS}")
    set(ZLIB_VERSION_STRING "1.4")
    set(ZLIB_VERSION "1.4")
endmacro()
RegisterFindPackageHandler(ZLIB _FoEngineHandleZlibFindPackage)

# Monocypher
SetValue(FO_MONOCYPHER_DIR "${FO_ENGINE_ROOT}/ThirdParty/Monocypher")
SetValue(FO_MONOCYPHER_SOURCE
    "${FO_MONOCYPHER_DIR}/src/monocypher.h"
    "${FO_MONOCYPHER_DIR}/src/monocypher.c")
AddStaticThirdPartyLibrary(Monocypher
    SOURCE_LIST FO_MONOCYPHER_SOURCE
    APPEND_TO FO_ESSENTIALS_LIBS
    INCLUDE_DIRS "${FO_MONOCYPHER_DIR}/src")

# LibPNG
if(FO_BUILD_BAKER_LIB)
    StatusMessage("+ LibPNG")
    SetValue(FO_PNG_DIR "${FO_ENGINE_ROOT}/ThirdParty/libpng")
    SetCacheValues(
        PNG_SHARED OFF
        PNG_STATIC ON
        PNG_FRAMEWORK OFF
        PNG_TESTS OFF
        PNG_TOOLS OFF
        PNG_DEBUG OFF
        PNG_HARDWARE_OPTIMIZATIONS ON
        PNG_BUILD_ZLIB OFF
        ld-version-script OFF)
    SetCacheValues(AWK IGNORE)
    AddSubdirectory("${FO_PNG_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    SetTargetsFolder("ThirdParty/Dummy" png_genfiles)
    AddSystemIncludeDirectories("${FO_PNG_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/${FO_PNG_DIR}")
    AppendList(FO_BAKER_LIBS png_static)
    AppendList(FO_DUMMY_TARGETS png_genfiles)
    DisableLibWarnings(png_static)
endif()

# earcut.hpp
if(FO_BUILD_BAKER_LIB)
    StatusMessage("+ earcut.hpp")
    SetValue(FO_EARCUT_DIR "${FO_ENGINE_ROOT}/ThirdParty/earcut")
    AddSystemIncludeDirectories("${FO_EARCUT_DIR}/include")
endif()

# Clipper2
if(FO_BUILD_BAKER_LIB)
    SetValue(FO_CLIPPER2_DIR "${FO_ENGINE_ROOT}/ThirdParty/clipper2")
    SetValue(FO_CLIPPER2_SOURCE
        "${FO_CLIPPER2_DIR}/src/clipper.engine.cpp"
        "${FO_CLIPPER2_DIR}/src/clipper.offset.cpp")
    AddStaticThirdPartyLibrary(Clipper2
        SOURCE_LIST FO_CLIPPER2_SOURCE
        APPEND_TO FO_BAKER_LIBS
        INCLUDE_DIRS "${FO_CLIPPER2_DIR}/include")
    DisableLibWarnings(Clipper2)
endif()

# Ogg
SetValue(FO_OGG_DIR "${FO_ENGINE_ROOT}/ThirdParty/ogg")
SetValue(FO_OGG_CONFIG_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/ThirdParty/ogg/include")
include(CheckIncludeFiles)
check_include_files(inttypes.h INCLUDE_INTTYPES_H)
check_include_files(stdint.h INCLUDE_STDINT_H)
check_include_files(sys/types.h INCLUDE_SYS_TYPES_H)
foreach(oggIncludeVar IN ITEMS INCLUDE_INTTYPES_H INCLUDE_STDINT_H INCLUDE_SYS_TYPES_H)
    if(NOT DEFINED ${oggIncludeVar} OR "${${oggIncludeVar}}" STREQUAL "")
        SetValue(${oggIncludeVar} 0)
    endif()
endforeach()
SetValue(SIZE16 int16_t)
SetValue(USIZE16 uint16_t)
SetValue(SIZE32 int32_t)
SetValue(USIZE32 uint32_t)
SetValue(SIZE64 int64_t)
SetValue(USIZE64 uint64_t)
include("${FO_OGG_DIR}/cmake/CheckSizes.cmake")
# (FOnline Patch) The engine builds Ogg through a custom static target instead
# of upstream CMake, so generate the Unix type header that os_types.h includes
configure_file("${FO_OGG_DIR}/include/ogg/config_types.h.in" "${FO_OGG_CONFIG_INCLUDE_DIR}/ogg/config_types.h" @ONLY)
SetValue(FO_OGG_SOURCE
    "${FO_OGG_DIR}/src/bitwise.c"
    "${FO_OGG_DIR}/src/framing.c")
AddStaticThirdPartyLibrary(Ogg
    SOURCE_LIST FO_OGG_SOURCE
    APPEND_TO FO_CLIENT_LIBS
    INCLUDE_DIRS "${FO_OGG_DIR}/include" "${FO_OGG_CONFIG_INCLUDE_DIR}")

# Vorbis
SetValue(FO_VORBIS_DIR "${FO_ENGINE_ROOT}/ThirdParty/Vorbis")
SetValue(FO_VORBIS_SOURCE
    "${FO_VORBIS_DIR}/lib/analysis.c"
    "${FO_VORBIS_DIR}/lib/bitrate.c"
    "${FO_VORBIS_DIR}/lib/block.c"
    "${FO_VORBIS_DIR}/lib/codebook.c"
    "${FO_VORBIS_DIR}/lib/envelope.c"
    "${FO_VORBIS_DIR}/lib/floor0.c"
    "${FO_VORBIS_DIR}/lib/floor1.c"
    "${FO_VORBIS_DIR}/lib/info.c"
    "${FO_VORBIS_DIR}/lib/lookup.c"
    "${FO_VORBIS_DIR}/lib/lpc.c"
    "${FO_VORBIS_DIR}/lib/lsp.c"
    "${FO_VORBIS_DIR}/lib/mapping0.c"
    "${FO_VORBIS_DIR}/lib/mdct.c"
    "${FO_VORBIS_DIR}/lib/psy.c"
    "${FO_VORBIS_DIR}/lib/registry.c"
    "${FO_VORBIS_DIR}/lib/res0.c"
    "${FO_VORBIS_DIR}/lib/sharedbook.c"
    "${FO_VORBIS_DIR}/lib/smallft.c"
    "${FO_VORBIS_DIR}/lib/synthesis.c"
    "${FO_VORBIS_DIR}/lib/vorbisenc.c"
    "${FO_VORBIS_DIR}/lib/vorbisfile.c"
    "${FO_VORBIS_DIR}/lib/window.c")
AddStaticThirdPartyLibrary(Vorbis
    SOURCE_LIST FO_VORBIS_SOURCE
    APPEND_TO FO_CLIENT_LIBS
    INCLUDE_DIRS "${FO_VORBIS_DIR}/include" "${FO_VORBIS_DIR}/lib"
    LINK_LIBS Ogg)

# Theora
SetValue(FO_THEORA_DIR "${FO_ENGINE_ROOT}/ThirdParty/Theora")
SetValue(FO_THEORA_SOURCE
    "${FO_THEORA_DIR}/lib/apiwrapper.c"
    "${FO_THEORA_DIR}/lib/bitpack.c"
    "${FO_THEORA_DIR}/lib/decapiwrapper.c"
    "${FO_THEORA_DIR}/lib/decinfo.c"
    "${FO_THEORA_DIR}/lib/decode.c"
    "${FO_THEORA_DIR}/lib/dequant.c"
    "${FO_THEORA_DIR}/lib/encfrag.c"
    "${FO_THEORA_DIR}/lib/encinfo.c"
    "${FO_THEORA_DIR}/lib/encoder_disabled.c"
    "${FO_THEORA_DIR}/lib/enquant.c"
    "${FO_THEORA_DIR}/lib/fdct.c"
    "${FO_THEORA_DIR}/lib/fragment.c"
    "${FO_THEORA_DIR}/lib/huffdec.c"
    "${FO_THEORA_DIR}/lib/huffenc.c"
    "${FO_THEORA_DIR}/lib/idct.c"
    "${FO_THEORA_DIR}/lib/info.c"
    "${FO_THEORA_DIR}/lib/internal.c"
    "${FO_THEORA_DIR}/lib/mathops.c"
    "${FO_THEORA_DIR}/lib/mcenc.c"
    "${FO_THEORA_DIR}/lib/quant.c"
    "${FO_THEORA_DIR}/lib/rate.c"
    "${FO_THEORA_DIR}/lib/state.c"
    "${FO_THEORA_DIR}/lib/tokenize.c")
AddStaticThirdPartyLibrary(Theora
    SOURCE_LIST FO_THEORA_SOURCE
    APPEND_TO FO_CLIENT_LIBS
    INCLUDE_DIRS "${FO_THEORA_DIR}/include")

# FreeType
# The engine's include/ comes first, so its ftoption.h and ftmodule.h replace the upstream configuration headers
SetValue(FO_FREETYPE_DIR "${FO_ENGINE_ROOT}/ThirdParty/freetype")
include("${FO_FREETYPE_DIR}/freetype.cmake")
AddStaticThirdPartyLibrary(FreeType
    SOURCE_LIST FO_FREETYPE_SOURCE
    APPEND_TO FO_CLIENT_LIBS
    INCLUDE_DIRS "${FO_FREETYPE_DIR}/include" "${FO_FREETYPE_DIR}/freetype/include")
TargetCompileDefinitions(FreeType PRIVATE FT2_BUILD_LIBRARY)

# GLM
StatusMessage("+ GLM")
AddSystemIncludeDirectories("${FO_ENGINE_ROOT}/ThirdParty/glm")
AppendList(FO_ESSENTIALS_SOURCE "$<$<BOOL:${MSVC}>:${FO_ENGINE_ROOT}/ThirdParty/glm/util/glm.natvis>")

# ozz-animation
if(FO_ENABLE_3D AND FO_BUILD_COMMON_LIB)
    SetValue(FO_OZZ_DIR "${FO_ENGINE_ROOT}/ThirdParty/ozz-animation")
    SetValue(FO_OZZ_BASE_SOURCE
        "${FO_OZZ_DIR}/src/base/containers/string_archive.cc"
        "${FO_OZZ_DIR}/src/base/encode/group_varint.cc"
        "${FO_OZZ_DIR}/src/base/io/archive.cc"
        "${FO_OZZ_DIR}/src/base/io/stream.cc"
        "${FO_OZZ_DIR}/src/base/log.cc"
        "${FO_OZZ_DIR}/src/base/maths/box.cc"
        "${FO_OZZ_DIR}/src/base/maths/math_archive.cc"
        "${FO_OZZ_DIR}/src/base/maths/simd_math.cc"
        "${FO_OZZ_DIR}/src/base/maths/simd_math_archive.cc"
        "${FO_OZZ_DIR}/src/base/maths/soa_math_archive.cc"
        "${FO_OZZ_DIR}/src/base/memory/allocator.cc"
        "${FO_OZZ_DIR}/src/base/platform.cc")
    SetValue(FO_OZZ_ANIMATION_SOURCE
        "${FO_OZZ_DIR}/src/animation/runtime/animation.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/animation_utils.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/blending_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/ik_aim_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/ik_two_bone_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/local_to_model_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/motion_blending_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/sampling_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/skeleton.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/skeleton_utils.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/track.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/track_sampling_job.cc"
        "${FO_OZZ_DIR}/src/animation/runtime/track_triggering_job.cc")

    AddStaticThirdPartyLibrary(ozz_base
        SOURCE_LIST FO_OZZ_BASE_SOURCE
        INCLUDE_DIRS "${FO_OZZ_DIR}/include")
    AppendList(FO_COMMON_LIBS ozz_base)
    AddStaticThirdPartyLibrary(ozz_animation
        SOURCE_LIST FO_OZZ_ANIMATION_SOURCE
        LINK_LIBS ozz_base)
    TargetIncludeDirectories(ozz_animation PRIVATE "${FO_OZZ_DIR}/src")

    if(FO_BUILD_CLIENT_LIB)
        AppendList(FO_CLIENT_LIBS ozz_animation)
    endif()

    if(FO_BUILD_BAKER_LIB)
        SetValue(FO_OZZ_ANIMATION_OFFLINE_SOURCE
            "${FO_OZZ_DIR}/src/animation/offline/additive_animation_builder.cc"
            "${FO_OZZ_DIR}/src/animation/offline/animation_builder.cc"
            "${FO_OZZ_DIR}/src/animation/offline/animation_optimizer.cc"
            "${FO_OZZ_DIR}/src/animation/offline/motion_extractor.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_animation.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_animation_archive.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_animation_utils.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_skeleton.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_skeleton_archive.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_track.cc"
            "${FO_OZZ_DIR}/src/animation/offline/raw_track_utils.cc"
            "${FO_OZZ_DIR}/src/animation/offline/skeleton_builder.cc"
            "${FO_OZZ_DIR}/src/animation/offline/track_builder.cc"
            "${FO_OZZ_DIR}/src/animation/offline/track_optimizer.cc")
        AddStaticThirdPartyLibrary(ozz_animation_offline
            SOURCE_LIST FO_OZZ_ANIMATION_OFFLINE_SOURCE
            APPEND_TO FO_BAKER_LIBS
            LINK_LIBS ozz_animation)
        TargetIncludeDirectories(ozz_animation_offline PRIVATE "${FO_OZZ_DIR}/src")
    endif()
endif()

# meshoptimizer
if(FO_ENABLE_3D AND FO_BUILD_BAKER_LIB)
    SetValue(FO_MESHOPTIMIZER_DIR "${FO_ENGINE_ROOT}/ThirdParty/meshoptimizer")
    SetValue(FO_MESHOPTIMIZER_SOURCE
        "${FO_MESHOPTIMIZER_DIR}/src/meshoptimizer.h"
        "${FO_MESHOPTIMIZER_DIR}/src/allocator.cpp"
        "${FO_MESHOPTIMIZER_DIR}/src/simplifier.cpp"
        "${FO_MESHOPTIMIZER_DIR}/src/vcacheoptimizer.cpp"
        "${FO_MESHOPTIMIZER_DIR}/src/vfetchoptimizer.cpp")
    AddStaticThirdPartyLibrary(meshoptimizer
        SOURCE_LIST FO_MESHOPTIMIZER_SOURCE
        APPEND_TO FO_BAKER_LIBS)
    TargetIncludeDirectories(meshoptimizer SYSTEM INTERFACE "${FO_MESHOPTIMIZER_DIR}/src")
endif()

# ufbx
if(FO_ENABLE_3D AND FO_BUILD_BAKER_LIB)
    SetValue(FO_UFBX_DIR "${FO_ENGINE_ROOT}/ThirdParty/ufbx")
    SetValue(FO_UFBX_SOURCE
        "${FO_UFBX_DIR}/ufbx.h"
        "${FO_UFBX_DIR}/ufbx.c")
    AddStaticThirdPartyLibrary(ufbx
        SOURCE_LIST FO_UFBX_SOURCE
        APPEND_TO FO_BAKER_LIBS
        INCLUDE_DIRS "${FO_UFBX_DIR}")
    TargetCompileDefinitions(ufbx PUBLIC "UFBX_NO_STDIO")
    TargetCompileDefinitions(ufbx PUBLIC "UFBX_EXTERNAL_MALLOC")
    AppendList(FO_ESSENTIALS_SOURCE "$<$<BOOL:${MSVC}>:${FO_UFBX_DIR}/misc/ufbx.natvis>")
    AppendList(FO_ESSENTIALS_SOURCE "$<$<BOOL:${MSVC}>:${FO_UFBX_DIR}/misc/ufbxi.natvis>")
endif()

# Json
StatusMessage("+ Json")
SetValue(FO_JSON_DIR "${FO_ENGINE_ROOT}/ThirdParty/Json")
AddSystemIncludeDirectories("${FO_JSON_DIR}")

# LibreSSL
if(FO_BUILD_COMMON_LIB OR (FO_BUILD_SERVER_LIB AND NOT FO_DISABLE_ASIO AND NOT FO_DISABLE_WEB_SOCKETS AND NOT FO_ANDROID))
    SetValue(FO_BUILD_OPENSSL_LIB ON)
endif()

if(FO_BUILD_OPENSSL_LIB)
    StatusMessage("+ LibreSSL")
    SetValue(FO_LIBRESSL_DIR "${FO_ENGINE_ROOT}/ThirdParty/LibreSSL")
    SetCacheValues(
        LIBRESSL_SKIP_INSTALL ON
        LIBRESSL_APPS OFF
        LIBRESSL_TESTS OFF
        ENABLE_ASM ON
        ENABLE_EXTRATESTS OFF
        ENABLE_NC OFF)
    AddSubdirectory("${FO_LIBRESSL_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    SetTargetsFolder("ThirdParty/Dummy" compat_obj crypto_obj ssl_obj tls_compat_obj tls_obj)
    # Xcode archives a static library only when the target compiles a source of its own, and the LibreSSL
    # archives are assembled purely from object-library inputs, so they would never be produced
    if(CMAKE_GENERATOR STREQUAL "Xcode")
        SetValue(FO_LIBRESSL_XCODE_ANCHOR "${CMAKE_CURRENT_BINARY_DIR}/LibreSSLXcodeAnchor.c")
        if(NOT EXISTS "${FO_LIBRESSL_XCODE_ANCHOR}")
            file(WRITE "${FO_LIBRESSL_XCODE_ANCHOR}" "typedef int FoLibreSslXcodeAnchor;\n")
        endif()
        target_sources(crypto PRIVATE "${FO_LIBRESSL_XCODE_ANCHOR}")
        target_sources(ssl PRIVATE "${FO_LIBRESSL_XCODE_ANCHOR}")
        target_sources(tls PRIVATE "${FO_LIBRESSL_XCODE_ANCHOR}")
    endif()
    AddSystemIncludeDirectories(
        "${FO_LIBRESSL_DIR}/include"
        "${CMAKE_CURRENT_BINARY_DIR}/${FO_LIBRESSL_DIR}/crypto"
        "${CMAKE_CURRENT_BINARY_DIR}/${FO_LIBRESSL_DIR}/ssl")
    SetCacheValues(LIBRESSL_FOUND ON)
    SetCacheValues(
        LIBRESSL_LIBRARIES "ssl;crypto;tls"
        LIBRESSL_INCLUDE_DIRS ""
        LIBRESSL_LIBRARY_DIRS "")
    AppendList(FO_COMMON_LIBS crypto)
    AppendList(FO_SERVER_LIBS ssl tls)
    AppendList(FO_DUMMY_TARGETS compat_obj crypto_obj ssl_obj tls_compat_obj tls_obj)
    DisableLibWarnings(ssl crypto tls crypto_obj ssl_obj tls_obj)
    foreach(compatTarget compat_obj tls_compat_obj)
        get_target_property(compatTargetType ${compatTarget} TYPE)
        if(NOT compatTargetType STREQUAL "INTERFACE_LIBRARY")
            DisableLibWarnings(${compatTarget})
        endif()
    endforeach()
endif()

# Asio & Websockets
if(NOT FO_DISABLE_ASIO AND NOT FO_ANDROID AND NOT FO_WEB AND FO_BUILD_SERVER_LIB)
    StatusMessage("+ Asio")
    SetValue(FO_ASIO_DIR "${FO_ENGINE_ROOT}/ThirdParty/Asio")
    AddSystemIncludeDirectories("${FO_ASIO_DIR}/include")

    if(NOT FO_DISABLE_WEB_SOCKETS)
        StatusMessage("+ Websockets")
        SetValue(FO_WEBSOCKETS_DIR "${FO_ENGINE_ROOT}/ThirdParty/websocketpp")
        AddSystemIncludeDirectories("${FO_WEBSOCKETS_DIR}")
        AddCompileDefinitionsList(FO_HAVE_WEB_SOCKETS=1)
    endif()

    AddCompileDefinitionsList(FO_HAVE_ASIO=1)
else()
    AddCompileDefinitionsList(
        FO_HAVE_ASIO=0
        FO_HAVE_WEB_SOCKETS=0)
endif()

# MongoDB and its private BSON dependency
if(FO_DATABASE_MONGO AND FO_BUILD_SERVER_LIB)
    StatusMessage("+ MongoDB and BSON")
    SetValue(FO_MONGODB_DIR "${FO_ENGINE_ROOT}/ThirdParty/mongo-c-driver")

    SetCacheValues(
        ENABLE_STATIC BUILD_ONLY
        ENABLE_TESTS OFF
        ENABLE_SSL OFF
        ENABLE_MONGODB_AWS_AUTH OFF
        ENABLE_SASL OFF
        ENABLE_ZLIB SYSTEM
        # Disable unbundled snappy and zstd so mongo-c cannot silently link host libraries
        ENABLE_SNAPPY OFF
        ENABLE_ZSTD OFF
        ENABLE_CLIENT_SIDE_ENCRYPTION OFF)
    SetCacheValues(
        ENABLE_SHARED OFF
        ENABLE_SRV OFF
        ENABLE_UNINSTALL OFF
        ENABLE_EXAMPLES OFF
        USE_BUNDLED_UTF8PROC ON)

    # MemorySanitizer does not intercept glibc strlcpy, so every string libbson copies with it reads as uninitialized;
    # the strncpy fallback is intercepted
    if(CMAKE_BUILD_TYPE MATCHES "^San_Memory")
        SetCacheValues(BSON_HAVE_STRLCPY 0)
    endif()

    SetCacheValues(ENABLE_MONGOC ON)

    AddSubdirectory("${FO_MONGODB_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    if(TARGET utf8proc_obj)
        SetTargetsFolder("ThirdParty/Dummy" utf8proc_obj)
    endif()

    AddSystemIncludeDirectories(
        "${CMAKE_CURRENT_BINARY_DIR}/${FO_MONGODB_DIR}/src/libbson/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MONGODB_DIR}/src/libbson/src")
    TargetCompileDefinitions(bson_static PRIVATE "BSON_COMPILATION;BSON_STATIC;JSONSL_PARSE_NAN")
    AddCompileDefinitionsList(BSON_COMPILATION BSON_STATIC JSONSL_PARSE_NAN)
    AppendList(FO_SERVER_LIBS bson_static)
    DisableLibWarnings(bson_static)

    if(ENABLE_MONGOC)
        AddSystemIncludeDirectories(
            "${CMAKE_CURRENT_BINARY_DIR}/${FO_MONGODB_DIR}/src/libmongoc/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MONGODB_DIR}/src/libmongoc/src")
        TargetCompileDefinitions(mongoc_static PRIVATE "BSON_COMPILATION;BSON_STATIC;JSONSL_PARSE_NAN")
        AppendList(FO_SERVER_LIBS mongoc_static)
        AppendList(FO_DUMMY_TARGETS utf8proc_obj)
        DisableLibWarnings(mongoc_static utf8proc_obj)
    endif()
endif()

# SQLite
if(FO_DATABASE_SQLITE AND FO_BUILD_SERVER_LIB)
    StatusMessage("+ SQLite")
    SetValue(FO_SQLITE_DIR "${FO_ENGINE_ROOT}/ThirdParty/sqlite")
    SetValue(FO_SQLITE_SOURCE
        "${FO_SQLITE_DIR}/sqlite3.c"
        "${FO_SQLITE_DIR}/sqlite3.h")
    AddStaticThirdPartyLibrary(sqlite
        SOURCE_LIST FO_SQLITE_SOURCE
        INCLUDE_DIRS "${FO_SQLITE_DIR}")
    AddSystemIncludeDirectories("${FO_SQLITE_DIR}")
    AppendList(FO_SERVER_LIBS sqlite)
    DisableLibWarnings(sqlite)
    # Serialized threading mode: the engine already serializes access per connection, and this keeps
    # SQLite's own mutexes available for the shared allocator the engine installs.
    # The omitted subsystems are ones a key-value store never reaches; leaving them in would only
    # grow the binary and the attack surface
    TargetCompileDefinitions(sqlite PRIVATE
        "SQLITE_THREADSAFE=1"
        "SQLITE_DEFAULT_MEMSTATUS=0"
        "SQLITE_OMIT_LOAD_EXTENSION"
        "SQLITE_OMIT_DEPRECATED"
        "SQLITE_OMIT_SHARED_CACHE"
        "SQLITE_OMIT_AUTOINIT"
        "SQLITE_DQS=0"
        "SQLITE_USE_URI=0")
endif()

# Dear ImGui
SetValue(FO_DEAR_IMGUI_DIR "${FO_ENGINE_ROOT}/ThirdParty/imgui")
SetValue(FO_IMGUI_SOURCE
    "${FO_DEAR_IMGUI_DIR}/imconfig.h"
    "${FO_DEAR_IMGUI_DIR}/imgui.cpp"
    "${FO_DEAR_IMGUI_DIR}/imgui.h"
    "${FO_DEAR_IMGUI_DIR}/imgui_draw.cpp"
    "${FO_DEAR_IMGUI_DIR}/imgui_internal.h"
    "${FO_DEAR_IMGUI_DIR}/imgui_tables.cpp"
    "${FO_DEAR_IMGUI_DIR}/imgui_widgets.cpp"
    "${FO_DEAR_IMGUI_DIR}/imstb_rectpack.h"
    "${FO_DEAR_IMGUI_DIR}/imstb_textedit.h"
    "${FO_DEAR_IMGUI_DIR}/imstb_truetype.h"
    "${FO_ENGINE_ROOT}/Source/Common/ImGuiExt/ImGuiConfig.h")
AddIncludeDirectories("${FO_ENGINE_ROOT}/Source/Common/ImGuiExt")
AddStaticThirdPartyLibrary(imgui
    SOURCE_LIST FO_IMGUI_SOURCE
    APPEND_TO FO_COMMON_LIBS
    INCLUDE_DIRS "${FO_DEAR_IMGUI_DIR}")
TargetCompileDefinitions(imgui PRIVATE "IMGUI_USER_CONFIG=\"ImGuiConfig.h\"")
AddCompileDefinitionsList("IMGUI_USER_CONFIG=\"ImGuiConfig.h\"")
AppendList(FO_ESSENTIALS_SOURCE "$<$<BOOL:${MSVC}>:${FO_DEAR_IMGUI_DIR}/misc/debuggers/imgui.natvis>")

# Catch2
SetValue(FO_CATCH2_DIR "${FO_ENGINE_ROOT}/ThirdParty/Catch2")
SetValue(FO_CATCH2_SOURCE
    "${FO_CATCH2_DIR}/catch_amalgamated.cpp"
    "${FO_CATCH2_DIR}/catch_amalgamated.hpp")
AddStaticThirdPartyLibrary(Catch2
    SOURCE_LIST FO_CATCH2_SOURCE
    APPEND_TO FO_TESTING_LIBS
    INCLUDE_DIRS "${FO_CATCH2_DIR}")
TargetCompileDefinitions(Catch2 PRIVATE "CATCH_AMALGAMATED_CUSTOM_MAIN")

# Native stack traces on Linux: LLVM libunwind walks the stack, libbacktrace names the frames
if(FO_LINUX)
    enable_language(ASM)
    SetValue(FO_LLVM_LIBUNWIND_DIR "${FO_ENGINE_ROOT}/ThirdParty/llvm-libunwind")
    SetValue(FO_LLVM_LIBUNWIND_SOURCE
        "${FO_LLVM_LIBUNWIND_DIR}/src/libunwind.cpp"
        "${FO_LLVM_LIBUNWIND_DIR}/src/UnwindRegistersRestore.S"
        "${FO_LLVM_LIBUNWIND_DIR}/src/UnwindRegistersSave.S")
    AddStaticThirdPartyLibrary(llvm-libunwind
        SOURCE_LIST FO_LLVM_LIBUNWIND_SOURCE
        APPEND_TO FO_ESSENTIALS_LIBS)
    TargetIncludeDirectories(llvm-libunwind PRIVATE "${FO_LLVM_LIBUNWIND_DIR}/include" "${FO_LLVM_LIBUNWIND_DIR}/src")
    TargetCompileDefinitions(llvm-libunwind PRIVATE _LIBUNWIND_IS_NATIVE_ONLY _LIBUNWIND_HIDE_SYMBOLS)
    # _LIBUNWIND_HIDE_SYMBOLS expects the library to be built with hidden visibility; without it -rdynamic exports its API
    TargetCompileOptions(llvm-libunwind PRIVATE -funwind-tables -fvisibility=hidden "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>")

    SetValue(FO_LIBBACKTRACE_DIR "${FO_ENGINE_ROOT}/ThirdParty/libbacktrace")
    SetValue(FO_LIBBACKTRACE_SOURCE
        "${FO_LIBBACKTRACE_DIR}/atomic.c"
        "${FO_LIBBACKTRACE_DIR}/dwarf.c"
        "${FO_LIBBACKTRACE_DIR}/elf.c"
        "${FO_LIBBACKTRACE_DIR}/fileline.c"
        "${FO_LIBBACKTRACE_DIR}/mmap.c"
        "${FO_LIBBACKTRACE_DIR}/mmapio.c"
        "${FO_LIBBACKTRACE_DIR}/posix.c"
        "${FO_LIBBACKTRACE_DIR}/sort.c"
        "${FO_LIBBACKTRACE_DIR}/state.c")
    AddStaticThirdPartyLibrary(libbacktrace
        SOURCE_LIST FO_LIBBACKTRACE_SOURCE
        APPEND_TO FO_ESSENTIALS_LIBS)
    TargetIncludeDirectories(libbacktrace PRIVATE "${FO_LIBBACKTRACE_DIR}")
    TargetCompileOptions(libbacktrace PRIVATE -funwind-tables -fvisibility=hidden)

    # Both read other frames' stack and debug info from inside crash handlers, uninstrumented like the system code they replace
    TargetCompileOptions(llvm-libunwind PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize=all>")
    TargetCompileOptions(libbacktrace PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize=all>")

    # Only the stack trace module sees the headers: the libunwind directory also holds an unwind.h that would shadow the
    # compiler's one for every other library
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Essentials/StackTrace.cpp" INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_SOURCE_DIR}/${FO_LLVM_LIBUNWIND_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/${FO_LIBBACKTRACE_DIR}")
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Essentials/StackTrace.cpp" COMPILE_DEFINITIONS _LIBUNWIND_IS_NATIVE_ONLY)
endif()

# SPARK particle simulation runtime and XML/binary serializer
if(FO_SPARK_PARTICLES AND (FO_BUILD_CLIENT_LIB OR FO_BUILD_BAKER_LIB))
    StatusMessage("+ SPARK particle runtime")
    SetValue(FO_SPARK_DIR "${FO_ENGINE_ROOT}/ThirdParty/spark")
    SetCacheValues(SPARK_STATIC_BUILD ON)
    AddSubdirectory("${FO_SPARK_DIR}/projects/engine/core" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    AddSubdirectory("${FO_SPARK_DIR}/projects/external/pugi" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    AddSystemIncludeDirectories("${FO_SPARK_DIR}/spark/include" "${FO_SPARK_DIR}/thirdparty/PugiXML")
    DisableLibWarnings(SPARK_Core PugiXML)

    if(FO_BUILD_CLIENT_LIB)
        AppendList(FO_CLIENT_LIBS SPARK_Core PugiXML)
    endif()
    if(FO_BUILD_BAKER_LIB)
        AppendList(FO_BAKER_LIBS SPARK_Core PugiXML)
    endif()
endif()

# Effekseer CPU simulation runtime. FOnline owns geometry generation and all
# graphics backends, so RendererCommon and the upstream renderer libraries are
# deliberately absent from the vendored tree and build graph
if(FO_EFFEKSEER_PARTICLES AND (FO_BUILD_CLIENT_LIB OR FO_BUILD_BAKER_LIB))
    StatusMessage("+ Effekseer particle runtime")
    SetValue(FO_EFFEKSEER_DIR "${FO_ENGINE_ROOT}/ThirdParty/Effekseer")
    include("${FO_EFFEKSEER_DIR}/FOnline.cmake")
    find_package(Threads REQUIRED)
    AddStaticThirdPartyLibrary(EffekseerCore
        SOURCE_LIST FO_EFFEKSEER_SOURCE
        INCLUDE_DIRS "${FO_EFFEKSEER_DIR}/Dev/Cpp/Effekseer"
        LINK_LIBS Threads::Threads)
    target_compile_features(EffekseerCore PUBLIC cxx_std_17)

    if(FO_BUILD_CLIENT_LIB)
        AppendList(FO_CLIENT_LIBS EffekseerCore)
    endif()
    if(FO_BUILD_BAKER_LIB)
        AppendList(FO_BAKER_LIBS EffekseerCore)
    endif()
endif()

# glslang & SPIRV-Cross
if(FO_BUILD_BAKER_LIB)
    StatusMessage("+ glslang")
    SetValue(FO_GLSLANG_DIR "${FO_ENGINE_ROOT}/ThirdParty/glslang")
    SetCacheValues(
        GLSLANG_TESTS OFF
        GLSLANG_ENABLE_INSTALL OFF
        BUILD_EXTERNAL OFF
        BUILD_WERROR OFF
        ENABLE_SPIRV ON
        ENABLE_HLSL OFF
        ENABLE_GLSLANG_BINARIES OFF
        ENABLE_RTTI ON
        ENABLE_EXCEPTIONS ON
        ENABLE_OPT OFF
        ENABLE_PCH OFF
        ALLOW_EXTERNAL_SPIRV_TOOLS OFF)

    if(FO_WEB)
        SetCacheValues(
            ENABLE_EMSCRIPTEN_SINGLE_FILE ON
            ENABLE_EMSCRIPTEN_ENVIRONMENT_NODE OFF)
    endif()

    AddSubdirectory("${FO_GLSLANG_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    AddSystemIncludeDirectories("${FO_GLSLANG_DIR}/glslang/Public" "${FO_GLSLANG_DIR}/SPIRV")
    AppendList(FO_BAKER_LIBS
        glslang
        glslang-default-resource-limits
        OSDependent
        SPIRV
        GenericCodeGen
        MachineIndependent)
    DisableLibWarnings(
        glslang
        glslang-default-resource-limits
        OSDependent
        SPIRV
        GenericCodeGen
        MachineIndependent)

    StatusMessage("+ SPIRV-Cross")
    SetValue(FO_SPIRV_CROSS_DIR "${FO_ENGINE_ROOT}/ThirdParty/SPIRV-Cross")
    SetCacheValues(
        SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS OFF
        SPIRV_CROSS_STATIC ON
        SPIRV_CROSS_SHARED OFF
        SPIRV_CROSS_CLI OFF
        SPIRV_CROSS_ENABLE_TESTS OFF
        SPIRV_CROSS_ENABLE_GLSL ON
        SPIRV_CROSS_ENABLE_HLSL ON
        SPIRV_CROSS_ENABLE_MSL ON
        SPIRV_CROSS_ENABLE_CPP OFF
        SPIRV_CROSS_ENABLE_REFLECT OFF
        SPIRV_CROSS_ENABLE_C_API OFF
        SPIRV_CROSS_ENABLE_UTIL OFF
        SPIRV_CROSS_SKIP_INSTALL ON)
    AddSubdirectory("${FO_SPIRV_CROSS_DIR}" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    AddSystemIncludeDirectories("${FO_SPIRV_CROSS_DIR}" "${FO_SPIRV_CROSS_DIR}/include")
    AppendList(FO_BAKER_LIBS spirv-cross-core spirv-cross-glsl spirv-cross-hlsl spirv-cross-msl)
    DisableLibWarnings(spirv-cross-core spirv-cross-glsl spirv-cross-hlsl spirv-cross-msl)

    # vkd3d-shader compiles the HLSL that SPIRV-Cross emits into DXBC at bake time, so Direct3D needs no compiler at runtime
    SetValue(FO_VKD3D_DIR "${FO_ENGINE_ROOT}/ThirdParty/vkd3d")
    include("${FO_VKD3D_DIR}/vkd3d.cmake")
    AddStaticThirdPartyLibrary(vkd3d-shader
        SOURCE_LIST FO_VKD3D_SHADER_SOURCE
        APPEND_TO FO_BAKER_LIBS
        INCLUDE_DIRS "${FO_VKD3D_DIR}/vkd3d/include")
    TargetIncludeDirectories(vkd3d-shader PRIVATE
        "${FO_VKD3D_DIR}"
        "${FO_VKD3D_DIR}/vkd3d/include/private"
        "${FO_VKD3D_DIR}/vkd3d/libs/vkd3d-shader"
        "${FO_VKD3D_SPIRV_INCLUDE_DIR}")
    TargetCompileDefinitions(vkd3d-shader
        PUBLIC VKD3D_STATIC_LIBRARY
        PRIVATE LIBVKD3D_SHADER_SOURCE VKD3D_DEBUG_ENV=VKD3D_SHADER_DEBUG
        "$<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0600>"
        "$<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS>"
        "$<$<PLATFORM_ID:Windows>:_USE_MATH_DEFINES>"
        "$<$<NOT:$<PLATFORM_ID:Windows>>:_GNU_SOURCE>"
        "$<$<PLATFORM_ID:Darwin,iOS>:_DARWIN_C_SOURCE>")
    SetTargetProperty(vkd3d-shader C_STANDARD 99)
endif()

# small_vector
AddSystemIncludeDirectories("${FO_ENGINE_ROOT}/ThirdParty/small_vector/source/include/gch")
AppendList(FO_ESSENTIALS_SOURCE
    "$<$<BOOL:${MSVC}>:${FO_ENGINE_ROOT}/ThirdParty/small_vector/source/support/visualstudio/small_vector.natvis>")

# unordered_dense
AddSystemIncludeDirectories("${FO_ENGINE_ROOT}/ThirdParty/unordered_dense/include")
AppendList(FO_ESSENTIALS_SOURCE
    "$<$<BOOL:${MSVC}>:${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/natvis/unordered_dense.natvis>")

# AngelScript scripting
if(FO_ANGELSCRIPT_SCRIPTING)
    StatusMessage("+ AngelScript")

    # AngelScript core
    SetValue(FO_ANGELSCRIPT_SDK_DIR "${FO_ENGINE_ROOT}/ThirdParty/AngelScript/sdk")
    SetCacheValues(ANGELSCRIPT_LIBRARY_NAME "AngelScriptCore")
    SetCacheValues(AS_DISABLE_INSTALL ON)
    AddSubdirectory("${FO_ANGELSCRIPT_SDK_DIR}/angelscript/projects/cmake" FOLDER "ThirdParty" EXCLUDE_FROM_ALL)
    # Nested AngelScript project() leaves CMAKE_CL_64 unset, so its MASM trampoline never joins the target.
    # Attach it from the parent on MSVC x64; without it LF_Baker fails to link CallX64
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        enable_language(ASM_MASM)
        target_sources(AngelScriptCore PRIVATE "${FO_ANGELSCRIPT_SDK_DIR}/angelscript/source/as_callfunc_x64_msvc_asm.asm")
    endif()
    TargetCompileDefinitions(AngelScriptCore PUBLIC AS_USE_NAMESPACE)
    TargetCompileDefinitions(AngelScriptCore PUBLIC AS_MODERN_THREADS)
    TargetCompileDefinitions(AngelScriptCore PUBLIC $<${expr_DebugBuild}:AS_DEBUG>)
    TargetCompileDefinitions(
        AngelScriptCore PUBLIC
        $<$<OR:$<BOOL:${FO_WEB}>,$<BOOL:${FO_MAC}>,$<BOOL:${FO_IOS}>,$<BOOL:${FO_ANDROID}>>:AS_MAX_PORTABILITY>)
    # The SDK exports its headers without SYSTEM. Xcode merges the two spellings of that path and keeps the first one,
    # so warnings in vendored headers would fail the build there
    SetTargetProperty(AngelScriptCore INTERFACE_INCLUDE_DIRECTORIES "")
    TargetIncludeDirectories(AngelScriptCore SYSTEM PUBLIC
        "${FO_ANGELSCRIPT_SDK_DIR}/angelscript/include"
        "${FO_ANGELSCRIPT_SDK_DIR}/angelscript/source")
    AppendList(FO_COMMON_LIBS AngelScriptCore)
    DisableLibWarnings(AngelScriptCore)

    # AngelScript preprocessor
    SetValue(FO_ANGELSCRIPT_PREPROCESSOR_DIR "${FO_ENGINE_ROOT}/ThirdParty/AngelScript/preprocessor")
    SetValue(FO_ANGELSCRIPT_PREPROCESSOR_SOURCE
        "${FO_ANGELSCRIPT_PREPROCESSOR_DIR}/preprocessor.h"
        "${FO_ANGELSCRIPT_PREPROCESSOR_DIR}/preprocessor.cpp")
    AddStaticThirdPartyLibrary(AngelScriptPreprocessor
        SOURCE_LIST FO_ANGELSCRIPT_PREPROCESSOR_SOURCE
        APPEND_TO FO_COMMON_LIBS)
    TargetIncludeDirectories(AngelScriptCore SYSTEM PUBLIC
        "${FO_ANGELSCRIPT_PREPROCESSOR_DIR}")
endif()

# Managed scripting runtime (Mono)
if(FO_MANAGED_SCRIPTING)
    StatusMessage("+ Managed runtime (Mono)")

    SetValue(FO_MONO_CONFIGURATION $<IF:${expr_DebugBuild},Debug,Release>)
    SetValue(FO_MONO_TRIPLET ${FO_MONO_OS}.${FO_MONO_ARCH}.${FO_MONO_CONFIGURATION})
    file(STRINGS "${FO_ENGINE_ROOT}/ThirdParty/dotnet-runtime" FO_MONO_RUNTIME_VERSION LIMIT_COUNT 1)
    string(REPLACE "/" "_" FO_MONO_RUNTIME_VERSION "${FO_MONO_RUNTIME_VERSION}")
    string(REPLACE "\\" "_" FO_MONO_RUNTIME_VERSION "${FO_MONO_RUNTIME_VERSION}")

    # Keep in sync with buildtools.py so subset, cmake args, and source patches invalidate only their platforms
    if(FO_WEB)
        TemporaryCompat(BrowserMonoZlibPicDispatch "2027-01-20")
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators_wasmglue_asm_id_host_flags_zlib_dispatch_o0)
    elseif(FO_ANDROID)
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators_android_sources_isa_fallback_versioned_offsets_tool_shim_warnings)
    elseif(FO_MAC OR FO_IOS)
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators_apple_sources_v2)
    elseif(FO_LINUX)
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators_linux_signal_actions)
    elseif(FO_WINDOWS)
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators_embedded_debug_info_isa_fallback_suspend_retry_win7_stack_bounds_context_retry)
    else()
        SetValue(FO_MONO_READY_MARKER READY_${FO_MONO_RUNTIME_VERSION}_${FO_MONO_TRIPLET}_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators)
    endif()

    # dotnet/runtime's own paths sit close to MAX_PATH, and the default location adds the build
    # directory's name on top: the resource step of System.Globalization.Native runs at 297 characters
    # there and dies with `C1083: Cannot open compiler generated file`. FO_DOTNET_DIR is therefore an
    # override — point it at a short path, and it doubles as the place the runtime's own markers make
    # a repeat build a no-op
    if(NOT FO_DOTNET_DIR AND NOT "$ENV{FO_DOTNET_DIR}" STREQUAL "")
        if(CMAKE_HOST_WIN32)
            file(TO_CMAKE_PATH "$ENV{FO_DOTNET_DIR}" FO_DOTNET_DIR)
        else()
            SetValue(FO_DOTNET_DIR "$ENV{FO_DOTNET_DIR}")
        endif()
    endif()
    if(NOT FO_DOTNET_DIR)
        SetValue(FO_DOTNET_DIR ${CMAKE_CURRENT_BINARY_DIR}/dotnet)
    endif()
    SetValue(FO_MANAGED_RUNTIME_DIR ${FO_DOTNET_DIR}/output/mono/${FO_MONO_TRIPLET})
    SetValue(FO_MANAGED_RUNTIME_PAYLOAD_DIR ${FO_DOTNET_DIR}/output/managed-runtime/${FO_MONO_TRIPLET})
    SetValue(FO_MANAGED_RUNTIME_PAYLOAD_STAMP ${FO_DOTNET_DIR}/output/managed-runtime/${FO_MONO_TRIPLET}.ready)
    FileMakeDirectory(${FO_DOTNET_DIR})

    AddSystemIncludeDirectories(${FO_MANAGED_RUNTIME_DIR}/include/mono-2.0)

    if(NOT FO_MAC AND NOT FO_IOS)
        AddLinkDirectories(${FO_MANAGED_RUNTIME_DIR}/lib)
    endif()

    # dotnet/runtime builds the managed runtime with the host's own toolchain and has no Windows
    # cross-target, so a Windows target reachable by clang-cl still leaves the runtime out of reach.
    # The way across is a tree built on Windows and handed over through FO_MANAGED_RUNTIME_PREBUILT
    if(FO_WINDOWS AND NOT CMAKE_HOST_WIN32 AND "$ENV{FO_MANAGED_RUNTIME_PREBUILT}" STREQUAL "")
        AbortMessage("Managed runtime for Windows cannot be built on a non-Windows host (dotnet/runtime has no such cross-target); build it on Windows and point FO_MANAGED_RUNTIME_PREBUILT at the published output/mono/<triplet> tree")
    endif()

    # Xcode changes PATH for build phases, so retain the host interpreter selected during configure
    RequirePackage(Python3 3.11 REQUIRED COMPONENTS Interpreter)

    SetValue(FO_MONO_SETUP_ENV "FO_WORKSPACE=${FO_DOTNET_DIR}")

    # dotnet/runtime's Android build reads both paths from the environment and fails outright without
    # them (libs.native builds a Java part through the SDK), so they are handed over explicitly
    if(FO_ANDROID)
        if(ANDROID_NDK)
            AppendList(FO_MONO_SETUP_ENV "ANDROID_NDK_ROOT=${ANDROID_NDK}")
        else()
            AppendList(FO_MONO_SETUP_ENV "ANDROID_NDK_ROOT=$ENV{FO_ANDROID_NDK_ROOT}")
        endif()

        AppendList(FO_MONO_SETUP_ENV "ANDROID_SDK_ROOT=$ENV{FO_ANDROID_SDK_ROOT}")
    endif()

    # CoreLib reaches the OS through these shims, so they belong to the runtime rather than being an
    # extra. They are linked statically everywhere: Windows and WebAssembly cannot dlopen them at all
    if(FO_WEB)
        # Elsewhere the shim resolves ICU at load time; statically it needs ICU present, and none ships
        SetValue(FO_MANAGED_SHIM_LIBS System.Native)
    elseif(FO_WINDOWS)
        # Nothing to link there: System.Native is the Unix PAL dotnet/runtime does not build for Windows,
        # where CoreLib reaches the OS through Win32 P/Invokes Mono resolves by itself, and the
        # globalization shim ships only as a DLL import library and an LTCG archive no nm can read
        SetValue(FO_MANAGED_SHIM_LIBS "")
    elseif(FO_LINUX)
        # CoreLib hashes and Roslyn binds strong-named references through the OpenSSL shim; the shim opens the
        # system libssl itself, so linking it needs only libc (Init.cmake keeps the static LibreSSL unexported)
        SetValue(FO_MANAGED_SHIM_LIBS System.Native System.Globalization.Native System.Security.Cryptography.Native.OpenSsl)
    else()
        SetValue(FO_MANAGED_SHIM_LIBS System.Native System.Globalization.Native)
    endif()

    # The entry-point prefix does not follow the module name (System.Globalization.Native exports
    # GlobalizationNative_*), so each shim states its own instead of deriving one
    SetValue(FO_MANAGED_SHIM_PREFIX_System.Native SystemNative_)
    SetValue(FO_MANAGED_SHIM_PREFIX_System.Globalization.Native GlobalizationNative_)
    SetValue(FO_MANAGED_SHIM_PREFIX_System.Security.Cryptography.Native.OpenSsl CryptoNative_)

    # The archive name follows the target toolchain, not the host
    foreach(shimLib ${FO_MANAGED_SHIM_LIBS})
        SetValue(shimArchive "${FO_MANAGED_RUNTIME_DIR}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${shimLib}${CMAKE_STATIC_LIBRARY_SUFFIX}")
        AppendList(FO_MANAGED_PINVOKE_ARGS --library "${shimLib}=${FO_MANAGED_SHIM_PREFIX_${shimLib}}=${shimArchive}")
        AppendList(FO_MANAGED_SHIM_ARCHIVES "${shimArchive}")
    endforeach()

    # Taking an entry point's address keeps its whole object alive, so naming one a browser cannot honour
    # drags in a POSIX call Emscripten does not implement - see Docs/WebDebugging.md, "Managed Runtime On Wasm"
    if(FO_WEB)
        SetValue(FO_MANAGED_WEB_EXCLUDED_ENTRY_POINTS
            SystemNative_FreeLibrary SystemNative_GetDefaultSearchOrderPseudoHandle SystemNative_GetLoadLibraryError
            SystemNative_GetProcAddress SystemNative_LoadLibrary
            SystemNative_ForkAndExecProcess SystemNative_GetPriority SystemNative_GetRLimit SystemNative_GetSid
            SystemNative_Kill SystemNative_SchedGetAffinity SystemNative_SchedSetAffinity SystemNative_SetPriority
            SystemNative_SetRLimit SystemNative_SysLog SystemNative_WaitIdAnyExitedNoHangNoWait SystemNative_WaitPidExitedNoHang
            SystemNative_GetEGid SystemNative_GetEUid SystemNative_GetGroupList SystemNative_GetGroupName
            SystemNative_GetGroups SystemNative_GetPwNamR SystemNative_GetPwUidR SystemNative_SetEUid
            SystemNative_GetOSArchitecture SystemNative_GetUnixRelease SystemNative_GetUnixVersion
            SystemNative_GetCpuUtilization
            SystemNative_FLock SystemNative_LockFileRegion SystemNative_MAdvise SystemNative_MMap SystemNative_MProtect
            SystemNative_MSync SystemNative_MUnmap SystemNative_ShmOpen SystemNative_ShmUnlink SystemNative_Sync)

        foreach(excludedEntryPoint ${FO_MANAGED_WEB_EXCLUDED_ENTRY_POINTS})
            AppendList(FO_MANAGED_PINVOKE_ARGS --exclude "${excludedEntryPoint}")
        endforeach()
    endif()

    # WebAssembly has no JIT, so the interpreter is mandatory - and it is built as its own archive that has
    # to precede monosgen, whose own interp-stubs.c would otherwise answer and abort on first managed call
    if(FO_WEB)
        AppendList(FO_COMMON_SYSTEM_LIBS mono-ee-interp)
    endif()

    SetValue(FO_MANAGED_RUNTIME_LIBS
        monosgen-2.0
        mono-component-debugger-stub-static
        mono-component-diagnostics_tracing-stub-static
        mono-component-hot_reload-stub-static
        mono-component-marshal-ilgen-stub-static
        ${FO_MANAGED_SHIM_ARCHIVES}
        minipal)

    foreach(runtimeLib ${FO_MANAGED_RUNTIME_LIBS})
        if(IS_ABSOLUTE "${runtimeLib}")
            SetValue(runtimeArchive "${runtimeLib}")
        else()
            SetValue(runtimeArchive "${FO_MANAGED_RUNTIME_DIR}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${runtimeLib}${CMAKE_STATIC_LIBRARY_SUFFIX}")
        endif()

        AppendList(FO_MANAGED_RUNTIME_ARCHIVES "${runtimeArchive}")

        # Xcode adds a configuration subdirectory to search paths; published Mono archives have none
        if(FO_MAC OR FO_IOS)
            SetValue(runtimeLib "${runtimeArchive}")
        endif()

        # The Android runtime publishes its shared library beside the archive, and a bare name links the shared
        # one, which hides the eglib symbols the allocator readback reads; the archive is what every host links
        if(FO_ANDROID)
            SetValue(runtimeLib "${runtimeArchive}")
        endif()

        AppendList(FO_COMMON_SYSTEM_LIBS "${runtimeLib}")
    endforeach()

    if(FO_WINDOWS)
        AppendList(FO_COMMON_SYSTEM_LIBS bcrypt)
    elseif(FO_MAC OR FO_IOS)
        # Static Mono and its PAL shims require these even when no SDL frontend is linked
        AppendList(FO_COMMON_SYSTEM_LIBS "-framework Foundation" "-framework CoreFoundation" objc)

        if(FO_IOS)
            AppendList(FO_COMMON_SYSTEM_LIBS icucore)
        endif()
    elseif(FO_WEB)
        # Mono's own exception archives stay out: they come from another compiler version, whose unwinder ABI this
        # link does not have, so the managed backend supplies the two functions they carry.
        # The interpreter's SIMD tables are their own archive and must match the runtime build, which
        # enables SIMD - taking the nosimd tables leaves their entries empty for opcodes it still runs
        AppendList(FO_COMMON_SYSTEM_LIBS mono-icall-table mono-wasm-simd)

        foreach(runtimeLib mono-ee-interp mono-icall-table mono-wasm-simd)
            AppendList(FO_MANAGED_RUNTIME_ARCHIVES "${FO_MANAGED_RUNTIME_DIR}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${runtimeLib}${CMAKE_STATIC_LIBRARY_SUFFIX}")
        endforeach()

        # Mono's browser runtime imports its scheduler and entropy from JavaScript. dotnet's own glue only
        # links stubs there and fills them from its JS host, which the engine does not run - so it supplies
        # the implementations itself, see Docs/WebDebugging.md, "Managed Runtime On Wasm"
        AddLinkOptionsList(--js-library ${FO_BUILDTOOLS_DIR}/web/managed-runtime.lib.js)
    endif()

    AddCustomCommand(OUTPUT ${FO_DOTNET_DIR}/${FO_MONO_READY_MARKER}
        BYPRODUCTS ${FO_MANAGED_RUNTIME_ARCHIVES}
        COMMAND ${CMAKE_COMMAND} -E env ${FO_MONO_SETUP_ENV}
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/buildtools.py"
            setup-mono ${FO_MONO_OS} ${FO_MONO_ARCH} ${FO_MONO_CONFIGURATION}
        WORKING_DIRECTORY ${FO_DOTNET_DIR}
        COMMENT "Setup Managed runtime"
        VERBATIM)

    AddCommandTarget(SetupManagedRuntime
        DEPENDS ${FO_DOTNET_DIR}/${FO_MONO_READY_MARKER}
        WORKING_DIRECTORY ${FO_DOTNET_DIR})
    AppendList(FO_GEN_DEPENDENCIES SetupManagedRuntime)

    # The published dotnet/runtime tree is a build input, not a deployable directory. Produce one
    # architecture-neutral view containing only CLR assemblies; the Managed baker puts this view in
    # its resource pack and native targets copy it only for unpackaged local execution.
    AddCustomCommand(OUTPUT ${FO_MANAGED_RUNTIME_PAYLOAD_STAMP}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/managed_runtime_payload.py"
            --runtime-dir "${FO_MANAGED_RUNTIME_DIR}"
            --output-dir "${FO_MANAGED_RUNTIME_PAYLOAD_DIR}"
            --stamp "${FO_MANAGED_RUNTIME_PAYLOAD_STAMP}"
        DEPENDS
            ${FO_DOTNET_DIR}/${FO_MONO_READY_MARKER}
            "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/managed_runtime_payload.py"
        WORKING_DIRECTORY ${FO_DOTNET_DIR}
        COMMENT "Prepare Managed runtime resource payload"
        VERBATIM)

    AddCommandTarget(PrepareManagedRuntimePayload
        DEPENDS ${FO_MANAGED_RUNTIME_PAYLOAD_STAMP}
        WORKING_DIRECTORY ${FO_DOTNET_DIR})
    AddDependencies(PrepareManagedRuntimePayload SetupManagedRuntime)
    AppendList(FO_GEN_DEPENDENCIES PrepareManagedRuntimePayload)
endif()
