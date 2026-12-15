cmake_minimum_required(VERSION 3.22)

TemporaryCompat(RetiredDatabaseOptions "2026-12-31")
foreach(retiredOption FO_DISABLE_MONGO FO_DISABLE_SQLITE)
    if(DEFINED ${retiredOption} OR DEFINED ENV{${retiredOption}})
        AbortMessage("${retiredOption} was removed. Select positive FO_DATABASE_MONGO/FO_DATABASE_SQLITE options with SetOptionValues; clear the retired cache entry")
    endif()
endforeach()

# === Stage: Init ===
# Establishes baseline configuration: project options, target platform,
# compiler/link flags, configurations, output directories, build hash.
# Add or override behaviour via AddStageHook(Init Pre|Post <macro-name>).


StatusMessage("Start project generation")

# Options
DeclareRequiredValueOptions(BAKING
	FO_MAIN_CONFIG "Main project config"
	FO_DEV_NAME "Short name for project"
	FO_NICE_NAME "More readable name for project"
	FO_GEOMETRY "HEXAGONAL or SQUARE geometry mode"
	FO_MAP_HEX_WIDTH "Map hex width in pixels"
	FO_MAP_HEX_HEIGHT "Map hex height in pixels"
	FO_MAP_CAMERA_ANGLE "Map camera angle in degrees")

DeclareRequiredValueOptions(
	FO_OUTPUT_PATH "Common output path")

DeclareValueOptions(BAKING
	FO_MAP_MAX_SIZE "Maximum map width and height in cells" 4000
	FO_EFFECT_SCRIPT_VALUES "Number of float slots in ScriptValueBuf (must be multiple of 4)" 16
	FO_EFFECT_MAX_PASSES "Maximum number of passes per effect" 6
	FO_MODEL_LAYERS_COUNT "Number of model rendering layers" 30
	FO_MODEL_MAX_TEXTURES "Maximum textures per 3D model" 8
	FO_MODEL_MAX_BONES "Maximum bone matrices per 3D model" 54
	FO_MODEL_BONES_PER_VERTEX "Number of bone influences per 3D vertex" 4)

DeclareValueOptions(
	FO_APP_ICON "Executable file icon" ""
	FO_CXX_STANDARD "C++ standard for project compilation (must be at least 20)" 20
	FO_UNITY_BUILD_BATCH_SIZE "Sources per unity build batch (positive integer)" 32
	FO_BINARY_OUTPUT_POSTFIX "Postfix appended to binary output directory names" ""
	FO_EMBEDDED_DATA_CAPACITY "Capacity for embedded data in binaries" 400000
	FO_STRING_INLINE_CAPACITY "Characters kept inside a string before it allocates (one less than a multiple of 8)" 31
	FO_MAX_CALL_ARGS "Maximum arguments of one script call including the entity or client receiver (16 to 64)" 16
	FO_TRACE_CATEGORIES "Profiling categories compiled into Tracy configurations: empty for every zone category, Name to keep, +Name to add (opt-in Memory, Log), -Name to drop" ""
	FO_MSAN_LIBCXX_ROOT "Path to an MSan-instrumented libc++ install prefix for San_Memory builds" ""
	FO_MSAN_IGNORELIST "Path to MemorySanitizer ignorelist" "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/sanitizers/msan-ignorelist.txt"
	FO_RESHARPER_SETTINGS "Path to ReSharper solution settings (empty is default config)" ""
	FO_AGENT_INTERFACE_ROLES "Roles that compile the agent interface in, as space-separated Role[:scopes] entries over Client, Server, Mapper, Viewers and Baker with scopes observe,control,develop,operate. Empty compiles it out" "")

DeclareBoolOptions(BAKING
	FO_MAP_WIDE_COORDS "Signed 32-bit map cell coordinates instead of 16-bit" OFF
	FO_ENABLE_3D "Supporting of 3d models" OFF
	FO_SPARK_PARTICLES "Supporting of SPARK particles" OFF
	FO_EFFEKSEER_PARTICLES "Supporting of Effekseer particles" OFF
	FO_NATIVE_SCRIPTING "Supporting of Native scripting" OFF
	FO_ANGELSCRIPT_SCRIPTING "Supporting of AngelScript scripting" OFF
	FO_MANAGED_SCRIPTING "Support Managed scripting" OFF
	FO_DATA_SOURCE_DAT "Enable DAT 2.0 and 2.1 resource archives" OFF
	FO_DATA_SOURCE_ZIP "Enable external ZIP and BOS resource archives" OFF
	FO_IMAGE_FRM "Enable the FRM image importer" OFF
	FO_IMAGE_RIX "Enable the RIX image importer" OFF
	FO_IMAGE_ART "Enable the ART image importer" OFF
	FO_IMAGE_SPR "Enable the SPR image importer" OFF
	FO_IMAGE_ZAR "Enable the ZAR image importer" OFF
	FO_IMAGE_TIL "Enable the TIL image importer" OFF
	FO_IMAGE_MOS "Enable the MOS image importer" OFF
	FO_IMAGE_BAM "Enable the BAM image importer" OFF
	FO_AUDIO_ACM "Enable the ACM audio importer" OFF)

DeclareBoolOptions(
	FO_DISABLE_RPMALLOC "Force disable using of Rpmalloc" OFF
	FO_MEMORY_DIAGNOSTICS "Enable rpmalloc occupancy statistics in regular builds" OFF
	FO_DATABASE_JSON "Enable the JSON file database provider" OFF
	FO_DATABASE_SQLITE "Enable the SQLite CBOR database provider" OFF
	FO_DATABASE_MONGO "Enable the MongoDB database provider" OFF
	FO_PERSISTENT_CRITTER_POSITION "Store critter Hex, HexOffset, Elevation and Dir in the server database" ON
	FO_DISABLE_ASIO "Force disable using of Asio" OFF
	FO_DISABLE_WEB_SOCKETS "Force disable using of WebSockets" OFF
	FO_DISABLE_NAMESPACE "Force disable using of FOnline namespace" OFF
	FO_DISABLE_VULKAN "Force disable using of Vulkan rendering (built by default, headers vendored with SDL3, no SDK needed)" OFF
	FO_DISABLE_SDL_GPU "Force disable using of SDL_GPU rendering (Vulkan / Metal / D3D12 via SDL3)" OFF
	FO_UNITY_BUILD "Combine first-party C++ sources into unity build batches" OFF
	FO_VERBOSE_BUILD "Verbose build mode" OFF
	FO_BUILD_CLIENT "Build Client binaries" OFF
	FO_BUILD_SERVER "Build Server binaries" OFF
	FO_BUILD_MAPPER "Build Mapper binaries" OFF
	FO_BUILD_ASCOMPILER "Build AngelScript compiler" OFF
	FO_BUILD_BAKER "Build Baker binaries" OFF
	FO_UNIT_TESTS "Build only binaries for Unit Testing" OFF
	FO_CODE_COVERAGE "Build only binaries for Code Coverage reports" OFF)

ValidateProjectOptionNames()

# Quiet all non-error messages instead ourself
if(FO_VERBOSE_BUILD)
	StatusMessage("Verbose build mode")
	SetCacheValues(CMAKE_VERBOSE_MAKEFILE ON)
else()
	SetCacheValues(CMAKE_VERBOSE_MAKEFILE OFF)
endif()

# Global options
SetValue(CMAKE_POLICY_VERSION_MINIMUM 3.22)
SetCacheValues(
	CMAKE_EXPORT_COMPILE_COMMANDS ON
	BUILD_SHARED_LIBS OFF
	BUILD_TESTING OFF
	SKIP_INSTALL_ALL ON) # Generate compile_commands.json
SetGlobalProperty(USE_FOLDERS ON)

# Check options
RequireNonEmptyVariables(
	FO_MAIN_CONFIG
	FO_DEV_NAME
	FO_NICE_NAME
	FO_GEOMETRY
	FO_MAP_HEX_WIDTH
	FO_MAP_HEX_HEIGHT
	FO_MAP_CAMERA_ANGLE
	FO_OUTPUT_PATH)

# Evaluate build hash
SetValue(FO_GIT_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
# Track the project's own Git identity so HEAD/ref changes reconfigure the build hash
include("${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/EngineVersion.cmake")
CollectGitHeadDependencies("${FO_GIT_ROOT}" FO_GIT_DEPENDENCIES)
if(NOT "${FO_GIT_DEPENDENCIES}" STREQUAL "")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${FO_GIT_DEPENDENCIES})
endif()
# Without Git, a repository or a first commit the random fallback below is the intended result, not an error
ExecuteProcess(COMMAND git rev-parse HEAD
	WORKING_DIRECTORY ${FO_GIT_ROOT}
	RESULT_VARIABLE FO_GIT_HASH_RESULT
	OUTPUT_VARIABLE FO_GIT_HASH
	ERROR_QUIET
	OUTPUT_STRIP_TRAILING_WHITESPACE)

if(FO_GIT_HASH_RESULT STREQUAL "0")
	SetValue(FO_BUILD_HASH ${FO_GIT_HASH})
else()
	StringRandom(randomHash LENGTH 40 ALPHABET "0123456789abcdef")
	SetValue(FO_BUILD_HASH ${randomHash}-random)
endif()

StatusMessage("Build hash: ${FO_BUILD_HASH}")

SetValue(FO_CODEGEN_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/codegen.py")

# Some info about build
StatusMessage("Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
StatusMessage("Generator: ${CMAKE_GENERATOR}")
StatusMessage("Operating system: ${CMAKE_SYSTEM_NAME}")

# Minimum supported toolchains
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 20)
        AbortMessage("Clang ${CMAKE_CXX_COMPILER_VERSION} is below the required minimum 20.0")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    # TODO: pin AppleClang/Xcode minimum once the macOS baseline is decided
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
        AbortMessage("GCC ${CMAKE_CXX_COMPILER_VERSION} is below the required minimum 13.0")
    endif()
elseif(MSVC)
    if(MSVC_VERSION LESS 1944)
        AbortMessage("MSVC ${MSVC_VERSION} is below the required minimum 1944 (toolset 14.44 / Visual Studio 2022 17.14).")
    endif()
else()
    AbortMessage("Unsupported compiler '${CMAKE_CXX_COMPILER_ID}'. Supported: Clang >= 20, GCC >= 13, MSVC >= 2022, AppleClang (any).")
endif()

DetectProcessorArchitecture(FO_PROCESSOR_ARCHITECTURE CMAKE_SYSTEM_PROCESSOR)

if(CMAKE_SYSTEM_PROCESSOR STREQUAL FO_PROCESSOR_ARCHITECTURE)
	StatusMessage("Processor: ${FO_PROCESSOR_ARCHITECTURE}")
else()
	StatusMessage("Processor: ${FO_PROCESSOR_ARCHITECTURE} (${CMAKE_SYSTEM_PROCESSOR})")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
	StatusMessage("CPU architecture: 64-bit")
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
	StatusMessage("CPU architecture: 32-bit")
else()
	AbortMessage("Invalid pointer size, nor 8 or 4 bytes")
endif()

# Build configuration
GetCMakeProperty(FO_MULTICONFIG GENERATOR_IS_MULTI_CONFIG)

if(FO_MULTICONFIG)
	SetValue(CMAKE_CONFIGURATION_TYPES ${FO_CONFIGURATION_TYPES} CACHE STRING "Forced by FOnline" FORCE)
endif()

AddConfiguration(Profiling_Total RelWithDebInfo)
AddConfiguration(Profiling_OnDemand RelWithDebInfo)
AddConfiguration(Debug_Profiling_Total Debug)
AddConfiguration(Debug_Profiling_OnDemand Debug)
AddConfiguration(Release_Ext Release)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	AddConfiguration(Release_Debugging RelWithDebInfo)
	AddConfiguration(San_Address RelWithDebInfo)
	AddConfiguration(Debug_San_Address Debug)
	SetValue(expr_SanitizerConfigs $<CONFIG:San_Address,Debug_San_Address>)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
	AddConfiguration(San_Address RelWithDebInfo)

	if(NOT FO_MANAGED_SCRIPTING)
		AddConfiguration(San_Memory RelWithDebInfo)
		AddConfiguration(San_MemoryWithOrigins RelWithDebInfo)
	endif()

	AddConfiguration(San_Undefined RelWithDebInfo)

	if(NOT FO_MANAGED_SCRIPTING)
		AddConfiguration(San_Thread RelWithDebInfo)
	endif()

	AddConfiguration(San_DataFlow RelWithDebInfo)
	AddConfiguration(San_Address_Undefined RelWithDebInfo)
	SetValue(expr_SanitizerConfigs
		$<CONFIG:San_Address,San_Memory,San_MemoryWithOrigins,San_Undefined,San_Thread,San_DataFlow,San_Address_Undefined>)
else()
	SetValue(expr_SanitizerConfigs 0)
endif()

if(FO_MULTICONFIG)
	StringReplace(";" " " configs "${CMAKE_CONFIGURATION_TYPES}")
	StatusMessage("Configurations: ${configs}")
else()
	if(NOT CMAKE_BUILD_TYPE)
		SetValue(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Forced by FOnline default" FORCE)
		StatusMessage("Configuration not set, defaulting to ${CMAKE_BUILD_TYPE}")
	endif()

	StatusMessage("Configuration: ${CMAKE_BUILD_TYPE}")

	if(FO_MANAGED_SCRIPTING AND CMAKE_BUILD_TYPE MATCHES "^San_Memory")
		AbortMessage("${CMAKE_BUILD_TYPE} is unavailable with FO_MANAGED_SCRIPTING: embedded Mono and its generated JIT code are not MemorySanitizer-instrumented, so the runtime produces false uninitialized-memory reports")
	elseif(FO_MANAGED_SCRIPTING AND CMAKE_BUILD_TYPE STREQUAL "San_Thread")
		AbortMessage("San_Thread is unavailable with FO_MANAGED_SCRIPTING: embedded Mono and its generated JIT code do not expose signal-based stop-the-world synchronization to ThreadSanitizer, so the runtime produces false data-race reports")
	endif()

	ListFind(FO_CONFIGURATION_TYPES "${CMAKE_BUILD_TYPE}" configurationIndex)

	if(configurationIndex EQUAL -1)
		AbortMessage("Invalid requested configuration type")
	endif()
endif()

# Basic compiler setup
SetValue(CMAKE_CXX_STANDARD ${FO_CXX_STANDARD})

SetValue(expr_DebugBuild $<CONFIG:Debug,Debug_Profiling_Total,Debug_Profiling_OnDemand,Debug_San_Address>)
SetValue(expr_FullOptimization $<CONFIG:Release_Ext>)
SetValue(expr_WebFullOptimization $<CONFIG:Release,Release_Ext>)
SetValue(expr_DebugInfo $<NOT:$<CONFIG:MinSizeRel>>)
SetValue(expr_WebDebugInfo $<NOT:$<CONFIG:Release,Release_Ext,MinSizeRel>>)
SetValue(expr_PrefixConfig $<NOT:$<CONFIG:Release,RelWithDebInfo,MinSizeRel,Release_Ext>>)
SetValue(expr_TracyEnabled $<CONFIG:Profiling_Total,Profiling_OnDemand,Debug_Profiling_Total,Debug_Profiling_OnDemand>)
SetValue(expr_TracyOnDemand $<CONFIG:Profiling_OnDemand,Debug_Profiling_OnDemand>)
SetValue(expr_RpmallocEnabled $<NOT:${expr_SanitizerConfigs}>)

AddCompileDefinitionsList(
	$<${expr_DebugBuild}:DEBUG>
	$<${expr_DebugBuild}:_DEBUG>
	$<${expr_DebugBuild}:FO_DEBUG=1>
	$<$<NOT:${expr_DebugBuild}>:NDEBUG>
	$<$<NOT:${expr_DebugBuild}>:FO_DEBUG=0>)

# AngelScript's hand-written native calling-convention trampolines (as_callfunc_x64_gcc.cpp, ...) are
# incompatible with sanitizer and coverage instrumentation: AddressSanitizer and GCC coverage cannot unwind
# a C++ exception thrown by a registered function back through the asm to AngelScript's catch (the call
# terminates instead of being translated to a script exception), and MemorySanitizer cannot track
# initialization through the asm (it reports false use-of-uninitialized). The engine already uses
# AngelScript's portable generic calling convention where native support is absent (e.g. wasm), and 32-bit
# ARM disables exceptions for the same trampoline reason. Force the portable path under ASan/MSan/coverage
# so those builds exercise the same engine and game logic over pure C++ marshalling. TSan keeps the native
# path (unaffected, and green there); UBSan keeps it too (its value-type misalignment is stack-layout-driven,
# not calling-convention-driven).
SetValue(expr_PortableScriptCalls
	$<OR:$<BOOL:${FO_CODE_COVERAGE}>,$<CONFIG:San_Address,San_Memory,San_MemoryWithOrigins,San_Address_Undefined>>)
AddCompileDefinitionsList($<${expr_PortableScriptCalls}:AS_MAX_PORTABILITY>)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	AddCompileOptionsList(
		$<$<CONFIG:San_Address>:/fsanitize=address>
		$<$<CONFIG:Release_Debugging>:/dynamicdeopt>)
	AddLinkOptionsList($<$<CONFIG:Release_Debugging>:/DYNAMICDEOPT>)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
	# Sanitizers require the real -fsanitize= flags at BOTH compile and link time (the matching runtime is
	# linked into the image). LLVM_USE_SANITIZER is LLVM's own project build switch and has no effect on a
	# normal project, so set the actual Clang flags per config. rpmalloc is already disabled for these
	# configs (see expr_RpmallocEnabled) so the sanitizer allocator can interpose
	AddCompileOptionsList(
		$<$<CONFIG:San_Address>:-fsanitize=address>
		$<$<CONFIG:San_Memory>:-fsanitize=memory>
		$<$<CONFIG:San_MemoryWithOrigins>:-fsanitize=memory>
		$<$<CONFIG:San_MemoryWithOrigins>:-fsanitize-memory-track-origins=2>
		$<$<CONFIG:San_Undefined>:-fsanitize=undefined>
		$<$<CONFIG:San_Thread>:-fsanitize=thread>
		$<$<CONFIG:San_DataFlow>:-fsanitize=dataflow>
		$<$<CONFIG:San_Address_Undefined>:-fsanitize=address$<COMMA>undefined>)
	AddLinkOptionsList(
		$<$<CONFIG:San_Address>:-fsanitize=address>
		$<$<CONFIG:San_Memory>:-fsanitize=memory>
		$<$<CONFIG:San_MemoryWithOrigins>:-fsanitize=memory>
		$<$<CONFIG:San_Undefined>:-fsanitize=undefined>
		$<$<CONFIG:San_Thread>:-fsanitize=thread>
		$<$<CONFIG:San_DataFlow>:-fsanitize=dataflow>
		$<$<CONFIG:San_Address_Undefined>:-fsanitize=address$<COMMA>undefined>)

	# Mono pins objects by conservatively scanning real thread stacks and never sees ASan fake frames, so a managed
	# reference held only in an instrumented native local is moved under it (see Docs/Testing.md)
	AddCompileOptionsList(
		$<$<AND:$<BOOL:${FO_MANAGED_SCRIPTING}>,$<CONFIG:San_Address,San_Address_Undefined>>:-fsanitize-address-use-after-return=never>)
endif()

SetValue(expr_MemorySanitizerConfigs $<CONFIG:San_Memory,San_MemoryWithOrigins>)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC AND CMAKE_SYSTEM_NAME MATCHES "Linux")
	if(NOT FO_MULTICONFIG AND CMAKE_BUILD_TYPE MATCHES "^San_Memory" AND "${FO_MSAN_LIBCXX_ROOT}" STREQUAL "")
		AbortMessage("${CMAKE_BUILD_TYPE} requires FO_MSAN_LIBCXX_ROOT pointing to an MSan-instrumented libc++ install prefix. Prepare it with BuildTools msan-libcxx.")
	endif()

	if(NOT "${FO_MSAN_LIBCXX_ROOT}" STREQUAL "")
		GetFilenameComponent(FO_MSAN_LIBCXX_ROOT "${FO_MSAN_LIBCXX_ROOT}" ABSOLUTE)
		SetValue(FO_MSAN_LIBCXX_INCLUDE_DIR "${FO_MSAN_LIBCXX_ROOT}/include/c++/v1")
		SetValue(FO_MSAN_LIBCXX_LIBRARY_DIR "${FO_MSAN_LIBCXX_ROOT}/lib")

		if(NOT EXISTS "${FO_MSAN_LIBCXX_INCLUDE_DIR}")
			AbortMessage("FO_MSAN_LIBCXX_ROOT does not contain include/c++/v1: ${FO_MSAN_LIBCXX_ROOT}")
		endif()
		if(NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libc++.so" AND NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libc++.a")
			AbortMessage("FO_MSAN_LIBCXX_ROOT does not contain libc++ under lib/: ${FO_MSAN_LIBCXX_ROOT}")
		endif()
		if(NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libc++abi.so" AND NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libc++abi.a")
			AbortMessage("FO_MSAN_LIBCXX_ROOT does not contain libc++abi under lib/: ${FO_MSAN_LIBCXX_ROOT}")
		endif()
		if(NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libunwind.so" AND NOT EXISTS "${FO_MSAN_LIBCXX_LIBRARY_DIR}/libunwind.a")
			AbortMessage("FO_MSAN_LIBCXX_ROOT does not contain libunwind under lib/: ${FO_MSAN_LIBCXX_ROOT}")
		endif()

		StatusMessage("MSan libc++ root: ${FO_MSAN_LIBCXX_ROOT}")
		add_compile_options(
			$<$<AND:${expr_MemorySanitizerConfigs},$<COMPILE_LANGUAGE:CXX>>:-nostdinc++>
			$<$<AND:${expr_MemorySanitizerConfigs},$<COMPILE_LANGUAGE:CXX>>:-isystem${FO_MSAN_LIBCXX_INCLUDE_DIR}>)
		AddLinkOptionsList(
			$<${expr_MemorySanitizerConfigs}:-stdlib=libc++>
			$<${expr_MemorySanitizerConfigs}:-L${FO_MSAN_LIBCXX_LIBRARY_DIR}>
			$<${expr_MemorySanitizerConfigs}:-Wl$<COMMA>-rpath$<COMMA>${FO_MSAN_LIBCXX_LIBRARY_DIR}>
			$<${expr_MemorySanitizerConfigs}:-lc++abi>
			$<${expr_MemorySanitizerConfigs}:-lunwind>)
	endif()

	if(EXISTS "${FO_MSAN_IGNORELIST}")
		AddCompileOptionsList($<${expr_MemorySanitizerConfigs}:-fsanitize-ignorelist=${FO_MSAN_IGNORELIST}>)
	endif()
endif()

# UBSan: there is no file-based ignorelist. The AngelScript value-type alignment UB was fixed at the source, so the
# ubsan-ignorelist.txt is gone entirely. The only UBSan suppressions left are the per-target vendored-third-party
# excuses in BuildTools/cmake/helpers/Build.cmake (DisableLibWarnings: -fno-sanitize=function,alignment for SQLite /
# AngelScript bytecode packing / C-callback idioms) — those are genuine upstream design, not our code

# Clang Thread Safety Analysis (https://clang.llvm.org/docs/ThreadSafetyAnalysis.html)
# Enforced as a hard error on every Clang toolchain (native clang, clang-cl, AppleClang, Emscripten, Android NDK).
# FO_TSA_* annotation macros are no-ops on MSVC/GCC, and third-party code is silenced via DisableLibWarnings, so the
# analysis is confined to first-party engine + SourceExt code. clang-cl uses the cl-style driver, so the GNU-style
# warning flags are routed through the clang front end with /clang:
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	if(MSVC)
		AddCompileOptionsList(/clang:-Wthread-safety /clang:-Werror=thread-safety)
	else()
		AddCompileOptionsList(-Wthread-safety -Werror=thread-safety)
	endif()
endif()

# Engine feature/backend toggles. These stay -D compiler defines because they gate whole files and headers
# and are evaluated as the first preprocessor decision — often before any engine header is included (e.g.
# test harnesses that lead with catch_amalgamated.hpp, or headers self-guarded with #if FO_ANGELSCRIPT_SCRIPTING
# before their own includes), so they must be defined without first pulling in EngineConfig.gen.h
AddCompileDefinitionsList(
	FO_DATA_SOURCE_DAT=$<BOOL:${FO_DATA_SOURCE_DAT}>
	FO_DATA_SOURCE_ZIP=$<BOOL:${FO_DATA_SOURCE_ZIP}>
	FO_DATABASE_JSON=$<BOOL:${FO_DATABASE_JSON}>
	FO_DATABASE_SQLITE=$<BOOL:${FO_DATABASE_SQLITE}>
	FO_DATABASE_MONGO=$<BOOL:${FO_DATABASE_MONGO}>
	FO_IMAGE_FRM=$<BOOL:${FO_IMAGE_FRM}>
	FO_IMAGE_RIX=$<BOOL:${FO_IMAGE_RIX}>
	FO_IMAGE_ART=$<BOOL:${FO_IMAGE_ART}>
	FO_IMAGE_SPR=$<BOOL:${FO_IMAGE_SPR}>
	FO_IMAGE_ZAR=$<BOOL:${FO_IMAGE_ZAR}>
	FO_IMAGE_TIL=$<BOOL:${FO_IMAGE_TIL}>
	FO_IMAGE_MOS=$<BOOL:${FO_IMAGE_MOS}>
	FO_IMAGE_BAM=$<BOOL:${FO_IMAGE_BAM}>
	FO_AUDIO_ACM=$<BOOL:${FO_AUDIO_ACM}>
	FO_ENABLE_3D=$<BOOL:${FO_ENABLE_3D}>
	FO_SPARK_PARTICLES=$<BOOL:${FO_SPARK_PARTICLES}>
	FO_EFFEKSEER_PARTICLES=$<BOOL:${FO_EFFEKSEER_PARTICLES}>
	FO_NATIVE_SCRIPTING=$<BOOL:${FO_NATIVE_SCRIPTING}>
	FO_ANGELSCRIPT_SCRIPTING=$<BOOL:${FO_ANGELSCRIPT_SCRIPTING}>
	FO_MANAGED_SCRIPTING=$<BOOL:${FO_MANAGED_SCRIPTING}>)

# The remaining engine settings (FO_GEOMETRY, FO_MAP_*, FO_EFFECT_*, FO_MODEL_*, FO_USE_NAMESPACE, FO_NO_*,
# FO_MAIN_CONFIG, ...) are value/shape config consumed only after an engine header is included; codegen emits
# them into EngineConfig.gen.h (pulled in at the top of BasicCore.h) to keep the compile command clean.
# Per-config defines (FO_DEBUG above) also stay compiler-side.
# Todo: FO_NO_EXTRA_ASSERTS=$<CONFIG:Release_Ext> after separating asserts from handled errors, which would
# make it per-config and keep it a compiler define

# Basic includes
AddIncludeDirectories(
	"${FO_ENGINE_ROOT}/Source/Essentials"
	"${FO_ENGINE_ROOT}/Source/Common"
	"${FO_ENGINE_ROOT}/Source/Server"
	"${FO_ENGINE_ROOT}/Source/Client"
	"${FO_ENGINE_ROOT}/Source/Tools"
	"${FO_ENGINE_ROOT}/Source/Scripting"
	"${FO_ENGINE_ROOT}/Source/Scripting/Managed"
	"${FO_ENGINE_ROOT}/Source/Frontend"
	"${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource")

# Headless configuration (without video/audio/input)
if(FO_BUILD_CLIENT OR FO_BUILD_SERVER OR FO_BUILD_MAPPER)
	SetValue(FO_HEADLESS_ONLY OFF)
else()
	SetValue(FO_HEADLESS_ONLY ON)
endif()

# Core libs to build
EnableCoreLibraryIfAny(
	FO_BUILD_COMMON_LIB
	FO_BUILD_CLIENT
	FO_BUILD_SERVER
	FO_BUILD_MAPPER
	FO_BUILD_ASCOMPILER
	FO_BUILD_BAKER
	FO_UNIT_TESTS
	FO_CODE_COVERAGE)
EnableCoreLibraryIfAny(
	FO_BUILD_CLIENT_LIB
	FO_BUILD_CLIENT
	FO_BUILD_MAPPER
	FO_BUILD_SERVER
	FO_BUILD_ASCOMPILER
	FO_BUILD_BAKER
	FO_UNIT_TESTS
	FO_CODE_COVERAGE)
EnableCoreLibraryIfAny(
	FO_BUILD_SERVER_LIB
	FO_BUILD_SERVER
	FO_UNIT_TESTS
	FO_CODE_COVERAGE)
EnableCoreLibraryIfAny(
	FO_BUILD_MAPPER_LIB
	FO_BUILD_MAPPER
	FO_UNIT_TESTS
	FO_CODE_COVERAGE)
EnableCoreLibraryIfAny(
	FO_BUILD_BAKER_LIB
	FO_BUILD_MAPPER
	FO_BUILD_ASCOMPILER
	FO_BUILD_BAKER
	FO_UNIT_TESTS
	FO_CODE_COVERAGE)
# Per OS configurations
if(WIN32)
	SetValue(FO_WINDOWS 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetValue(FO_HAVE_DIRECT_3D 1)

	if(CMAKE_SIZEOF_VOID_P EQUAL 8)
		SetBuildPlatformInfo("Windows-win64" "windows" "x64")
	else()
		SetBuildPlatformInfo("Windows-win32" "windows" "x86")
	endif()

	SetValue(CMAKE_SYSTEM_VERSION 6.1)
	AddCompileDefinitionsList(
		_WIN32_WINNT=0x0601
		UNICODE
		_UNICODE
		_CRT_SECURE_NO_WARNINGS
		_CRT_SECURE_NO_DEPRECATE
		_WINSOCK_DEPRECATED_NO_WARNINGS)

	AddCompileOptionsList(
		/permissive-
		/Zc:__cplusplus
		$<${expr_DebugBuild}:/RTC1>
		$<${expr_DebugBuild}:/GS>
		$<$<OR:${expr_DebugBuild},$<CONFIG:RelWithDebInfo>>:/JMC>
		$<$<NOT:${expr_DebugBuild}>:/sdl->
		/W4
		/EHsc
		/utf-8
		/volatile:iso
		/GR
		/bigobj
		$<${expr_FullOptimization}:/fp:fast>
		$<$<NOT:${expr_FullOptimization}>:/fp:precise>
		$<${expr_FullOptimization}:/GL>
		$<${expr_DebugInfo}:/Zi>)

	# Stack walking on 32-bit Windows follows the chain of saved frame pointers, and a function compiled without one
	# drops itself and everyone it calls out of every trace; on 64-bit Windows the function tables carry the walk instead
	if(CMAKE_SIZEOF_VOID_P EQUAL 4)
		AddCompileOptionsList(/Oy-)
	endif()

	if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		AddCompileOptionsList(/MP /Zc:preprocessor)
	endif()

	# MSBuild builds /m projects at once and each runs its own /MP compilers, so a cold build starts cores x cores cl.exe;
	# MultiToolTask with an enforced count caps the whole build at the core count
	if(CMAKE_GENERATOR MATCHES "Visual Studio")
		list(APPEND CMAKE_VS_GLOBALS "UseMultiToolTask=true" "EnforceProcessCountAcrossBuilds=true")
	endif()

	AddLinkOptionsList(
		/INCREMENTAL:NO
		/OPT:REF
		/OPT:NOICF
		$<${expr_FullOptimization}:/LTCG>
		$<IF:${expr_DebugInfo},/DEBUG:FULL,/DEBUG:NONE>)

	# The published Mono archives use the static CRT for every managed host
	if(FO_BUILD_CLIENT OR FO_MANAGED_SCRIPTING)
		AddCompileOptionsList($<${expr_DebugBuild}:/MTd> $<$<NOT:${expr_DebugBuild}>:/MT>)
	else()
		AddCompileOptionsList($<${expr_DebugBuild}:/MDd> $<$<NOT:${expr_DebugBuild}>:/MD>)
	endif()

	AppendList(FO_ESSENTIALS_SYSTEM_LIBS "user32" "ws2_32" "version" "winmm" "imm32" "dbghelp" "psapi" "bcrypt")

	if(NOT FO_HEADLESS_ONLY)
		AppendList(FO_RENDER_SYSTEM_LIBS "gdi32" "dxgi" "dxguid" "d3d11" "opengl32")
	endif()

elseif(CMAKE_SYSTEM_NAME MATCHES "Linux")
	SetValue(FO_LINUX 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetBuildPlatformInfo("Linux-${FO_PROCESSOR_ARCHITECTURE}" "linux" "${FO_PROCESSOR_ARCHITECTURE}")

	if(NOT FO_HEADLESS_ONLY)
		RequirePackage(X11 REQUIRED)
		RequirePackage(OpenGL REQUIRED)
		AppendList(FO_RENDER_SYSTEM_LIBS "GL")
	endif()

	AddNativeOptimizationFlags()
	AddLinkOptionsList(-rdynamic)

	# -rdynamic would also export the static LibreSSL, and a system libcrypto loaded later (the managed crypto shim
	# opens libssl itself) would bind its own internal calls to those unversioned definitions
	AddLinkOptionsList(-Wl,--exclude-libs,libssl.a:libcrypto.a:libtls.a)

	# A module without symbols is reported by its GNU build id, which finds the unstripped module offline
	AddLinkOptionsList(-Wl,--build-id)

	if(FO_BUILD_BAKER OR (FO_BUILD_CLIENT AND NOT FO_BUILD_LIBRARY) OR FO_MANAGED_SCRIPTING)
		AddCompileOptionsList(-fPIC)
	else()
		AddLinkOptionsList($<$<NOT:${expr_MemorySanitizerConfigs}>:-no-pie>)
	endif()

	if(FO_MANAGED_SCRIPTING)
		# Mono's x64 JIT needs low-address mappings. A non-PIE brk heap can occupy that
		# entire range before the first managed call when native allocations grow large
		AddLinkOptionsList($<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:-pie>)
	endif()

	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# PIC objects link into both shared libraries and PIE executables. Do not append -fPIE
		# after the global -fPIC above: Clang uses the last relocation model and would make
		# static Baker dependencies unsuitable for LF_BakerLib.so
		if(NOT FO_BUILD_BAKER AND NOT (FO_BUILD_CLIENT AND NOT FO_BUILD_LIBRARY) AND NOT FO_MANAGED_SCRIPTING)
			AddCompileOptionsList($<${expr_MemorySanitizerConfigs}:-fPIE>)
		endif()
		AddLinkOptionsList($<$<AND:${expr_MemorySanitizerConfigs},$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>>:-pie>)

		# Todo: using of libc++ leads to crash on any exception when trying to call free() with invalid pointer
		# Bug somehow connected with rpmalloc new operators overloading
		# add_compile_options_C_CXX(-stdlib=libc++)
		# add_link_options(-stdlib=libc++)
	endif()

elseif(CMAKE_SYSTEM_NAME MATCHES "Darwin")
	SetValue(FO_MAC 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetValue(FO_HAVE_METAL 1)
	SetBuildPlatformInfo("macOS-${FO_PROCESSOR_ARCHITECTURE}" "osx" "${FO_PROCESSOR_ARCHITECTURE}")

	if(NOT FO_HEADLESS_ONLY)
		RequirePackage(OpenGL REQUIRED)
		AppendList(FO_RENDER_SYSTEM_LIBS ${OPENGL_LIBRARIES})
	endif()

	AddNativeOptimizationFlags()
	AddLinkOptionsList(-rdynamic)

elseif(CMAKE_SYSTEM_NAME MATCHES "iOS")
	StatusMessage("Deployment target: ${DEPLOYMENT_TARGET}")

	SetValue(FO_IOS 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetValue(FO_OPENGL_ES 1)
	SetValue(FO_HAVE_METAL 1)

	if(PLATFORM STREQUAL "OS64")
		StatusMessage("Platform: Device")
		SetBuildPlatformInfo("iOS-arm64" "ios" "arm64")
	elseif(PLATFORM STREQUAL "SIMULATOR64")
		StatusMessage("Platform: Simulator")
		SetBuildPlatformInfo("iOS-simulator" "iossimulator" "${FO_PROCESSOR_ARCHITECTURE}")
	else()
		AbortMessage("Invalid iOS target platform ${PLATFORM}")
	endif()

	if(NOT FO_HEADLESS_ONLY)
		FindAndAppendLibraries(
			FO_RENDER_SYSTEM_LIBS
			OpenGLES
			Metal
			CoreGraphics
			QuartzCore
			UIKit
			AVFoundation
			GameController
			CoreMotion)
	endif()

	AddNativeOptimizationFlags()
	AppendList(FO_COMMON_SYSTEM_LIBS "iconv") # Todo: ios iconv workaround for SDL, remove in future updates

elseif(CMAKE_SYSTEM_NAME MATCHES "Android")
	SetValue(FO_ANDROID 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetValue(FO_OPENGL_ES 1)
	SetValue(FO_BUILD_PLATFORM "Android-${ANDROID_ABI}")
	SetValue(FO_BUILD_LIBRARY ON)
	SetValue(FO_MONO_OS "android")

	if(${ANDROID_ABI} STREQUAL "armeabi-v7a")
		SetBuildPlatformInfo("Android-${ANDROID_ABI}" "android" "arm32")
	elseif(${ANDROID_ABI} STREQUAL "arm64-v8a")
		SetBuildPlatformInfo("Android-${ANDROID_ABI}" "android" "arm64")
	elseif(${ANDROID_ABI} STREQUAL "x86")
		SetBuildPlatformInfo("Android-${ANDROID_ABI}" "android" "x86")
	endif()

	if(NOT FO_HEADLESS_ONLY)
		AppendList(FO_RENDER_SYSTEM_LIBS "GLESv3")
	endif()

	AppendList(FO_ESSENTIALS_SYSTEM_LIBS "android" "log" "atomic")
	AddNativeOptimizationFlags()
	AddLinkOptionsList(-pie)

elseif(CMAKE_SYSTEM_NAME MATCHES "Emscripten")
	SetValue(FO_WEB 1)
	SetValue(FO_HAVE_OPENGL 1)
	SetValue(FO_OPENGL_ES 1)
	SetBuildPlatformInfo("Web-wasm" "browser" "wasm")
	SetValue(CMAKE_EXECUTABLE_SUFFIX ".js")
	SetValue(webRuntimeMethods
		"['FS_createPath','FS_createDataFile','intArrayFromString','UTF8ToString','addRunDependency','removeRunDependency','autoResumeAudioContext','dynCall']")
	AddCompileOptionsList(
		$<${expr_WebDebugInfo}:-g3>
		$<${expr_WebFullOptimization}:-O3>
		$<${expr_WebFullOptimization}:-flto>
		-sDISABLE_EXCEPTION_CATCHING=0
		-sSTRICT=0)
	AddLinkOptionsList(
		$<${expr_WebDebugInfo}:-g3>
		$<${expr_WebDebugInfo}:-Wno-limited-postlink-optimizations>
		$<${expr_WebFullOptimization}:-O3>
		$<${expr_WebFullOptimization}:-flto>
		$<IF:${expr_DebugBuild},-O0,-O2>
		-sASSERTIONS=$<IF:${expr_DebugBuild},2,0>
		-sSTACK_OVERFLOW_CHECK=$<IF:${expr_DebugBuild},2,0>
		-sSTACK_SIZE=16777216
		-sINITIAL_MEMORY=268435456
		-sMAXIMUM_MEMORY=4294967296
		-sABORT_ON_WASM_EXCEPTIONS=1
		-sERROR_ON_UNDEFINED_SYMBOLS=1
		-sALLOW_MEMORY_GROWTH=1
		-sLZ4=1
		-sMIN_WEBGL_VERSION=2
		-sMAX_WEBGL_VERSION=2
		-sUSE_SDL=0
		-sFORCE_FILESYSTEM=1
		-sDYNAMIC_EXECUTION=0
		-sEXIT_RUNTIME=0
		-sEXPORTED_RUNTIME_METHODS=${webRuntimeMethods}
		-sDISABLE_EXCEPTION_CATCHING=0
		-sALLOW_TABLE_GROWTH=1
		-sSTRICT=0
		-sSTRICT_JS=1
		-sIGNORE_MISSING_MAIN=0
		-sAUTO_JS_LIBRARIES=0
		-sAUTO_NATIVE_LIBRARIES=0
		-sDEFAULT_TO_CXX=0
		-sUSE_GLFW=0
		-sALLOW_UNIMPLEMENTED_SYSCALLS=0
		-sEXPORTED_FUNCTIONS=['_main','_malloc','_free']
		-lhtml5
		-lGL
		-legl.js
		-lhtml5_webgl.js
		-lidbfs.js)

	if(FO_UNIT_TESTS)
		# The wasm unit-test executable links server code (DataBase file-lock, raw NetSockets) and the
		# mongo-c-driver, which reference POSIX functions/syscalls Emscripten does not implement (flock,
		# getpwuid_r, setsockopt, uname, getuid/geteuid). The web-runnable tests (AngelScript / serializer /
		# in-memory) never call those paths, so allow them as abort-if-called stubs purely so the test binary
		# links and runs under node. The shipping web client keeps the strict defaults above
		AddLinkOptionsList(
			-sERROR_ON_UNDEFINED_SYMBOLS=0
			-sALLOW_UNIMPLEMENTED_SYSCALLS=1)
	endif()

else()
	AbortMessage("Unknown OS")
endif()

if((FO_MAC OR FO_IOS) AND CMAKE_GENERATOR STREQUAL "Xcode")
	# Guarded modules may intentionally contribute no symbols; retain every archive member
	string(APPEND CMAKE_STATIC_LINKER_FLAGS " -no_warning_for_no_symbols")
endif()

# Vulkan support (enabled by default; opt out with FO_DISABLE_VULKAN). No external Vulkan SDK is
# needed: the build compiles against the Vulkan headers vendored with SDL3, and the loader is resolved
# dynamically through SDL at runtime (see Rendering-Vulkan.cpp), so vulkan-1.lib is not linked and the
# executable keeps no load-time vulkan-1.dll import
if(NOT FO_DISABLE_VULKAN AND NOT FO_HEADLESS_ONLY AND NOT FO_WEB)
	SetValue(FO_HAVE_VULKAN 1)
endif()

# SDL_GPU support (enabled by default; no external SDK: the vendored SDL3-static already carries the GPU drivers; web is excluded; opt out with FO_DISABLE_SDL_GPU)
if(NOT FO_DISABLE_SDL_GPU AND NOT FO_HEADLESS_ONLY AND NOT FO_WEB)
	SetValue(FO_HAVE_SDL_GPU 1)
endif()

# Agent interface: every Role[:scopes] entry compiles the agent host into that role, capped at the listed scopes.
# Roles absent from the list carry no transport, registry or role tools, so shipping clients omit Client
SetValue(FO_AGENT_ROLE_NAMES Client Server Mapper Viewers Baker)
SetValue(FO_AGENT_SCOPE_NAMES observe control develop operate)

foreach(agentRole CLIENT SERVER MAPPER VIEWERS BAKER)
	SetValue(FO_HAVE_AGENT_${agentRole} 0)
	SetValue(FO_AGENT_${agentRole}_SCOPES 0)
endforeach()

SetValue(FO_HAVE_AGENT_INTERFACE 0)
SetValue(FO_AGENT_BUILD_ROLES "")

if(FO_AGENT_INTERFACE_ROLES AND (FO_WINDOWS OR FO_LINUX OR FO_MAC))
	# Spaces separate entries as well as semicolons, so projects can pass the list through SetOptionValues
	StringReplace(" " ";" agentRoleEntries "${FO_AGENT_INTERFACE_ROLES}")

	foreach(agentEntry ${agentRoleEntries})
		StringRegexMatch("^([A-Za-z]+)(:([a-z,]+))?$" agentEntryMatch "${agentEntry}")

		if(NOT agentEntryMatch)
			AbortMessage("FO_AGENT_INTERFACE_ROLES entry '${agentEntry}' must be Role or Role:scope,scope")
		endif()

		SetValue(agentRoleName "${CMAKE_MATCH_1}")
		SetValue(agentScopeText "${CMAKE_MATCH_3}")
		StringToUpper("${agentRoleName}" agentRoleUpper)
		ListFind(FO_AGENT_ROLE_NAMES "${agentRoleName}" agentRoleIndex)

		if(agentRoleIndex EQUAL -1)
			AbortMessage("FO_AGENT_INTERFACE_ROLES role '${agentRoleName}' is not one of ${FO_AGENT_ROLE_NAMES}")
		endif()

		if(FO_HAVE_AGENT_${agentRoleUpper})
			AbortMessage("FO_AGENT_INTERFACE_ROLES lists role '${agentRoleName}' twice")
		endif()

		if(NOT agentScopeText)
			SetValue(agentScopeText "observe,control,develop,operate")
		endif()

		StringReplace("," ";" agentScopeList "${agentScopeText}")
		SetValue(agentScopeMask 0)

		foreach(agentScope ${agentScopeList})
			ListFind(FO_AGENT_SCOPE_NAMES "${agentScope}" agentScopeIndex)

			if(agentScopeIndex EQUAL -1)
				AbortMessage("FO_AGENT_INTERFACE_ROLES scope '${agentScope}' is not one of ${FO_AGENT_SCOPE_NAMES}")
			endif()

			MathExpr(agentScopeMask "${agentScopeMask} | (1 << ${agentScopeIndex})")
		endforeach()

		# Observation is the baseline of every host: identity, status and events
		MathExpr(agentScopeMask "${agentScopeMask} | 1")
		SetValue(FO_HAVE_AGENT_${agentRoleUpper} 1)
		SetValue(FO_AGENT_${agentRoleUpper}_SCOPES ${agentScopeMask})
		SetValue(FO_HAVE_AGENT_INTERFACE 1)

		# Role=mask pairs of the build marker that BuildTools/agent_release_guard.py reads from binaries
		if(FO_AGENT_BUILD_ROLES)
			SetValue(FO_AGENT_BUILD_ROLES "${FO_AGENT_BUILD_ROLES}+${agentRoleName}=${agentScopeMask}")
		else()
			SetValue(FO_AGENT_BUILD_ROLES "${agentRoleName}=${agentScopeMask}")
		endif()
		StatusMessage("Agent interface: ${agentRoleName} with scope mask ${agentScopeMask}")
	endforeach()

	# Mapper and viewers are built on ClientLib, whose agent code is the Client role
	if((FO_HAVE_AGENT_MAPPER OR FO_HAVE_AGENT_VIEWERS) AND NOT FO_HAVE_AGENT_CLIENT)
		AbortMessage("FO_AGENT_INTERFACE_ROLES Mapper and Viewers require the Client role")
	endif()
elseif(FO_AGENT_INTERFACE_ROLES)
	StatusMessage("Agent interface: disabled on this platform")
endif()

AddCompileDefinitionsList(
	FO_WINDOWS=${FO_WINDOWS}
	FO_LINUX=${FO_LINUX}
	FO_MAC=${FO_MAC}
	FO_ANDROID=${FO_ANDROID}
	FO_IOS=${FO_IOS}
	FO_WEB=${FO_WEB}
	FO_HAVE_OPENGL=${FO_HAVE_OPENGL}
	FO_OPENGL_ES=${FO_OPENGL_ES}
	FO_HAVE_DIRECT_3D=${FO_HAVE_DIRECT_3D}
	FO_HAVE_METAL=${FO_HAVE_METAL}
	FO_HAVE_VULKAN=${FO_HAVE_VULKAN}
	FO_HAVE_SDL_GPU=${FO_HAVE_SDL_GPU}
	FO_HAVE_AGENT_INTERFACE=${FO_HAVE_AGENT_INTERFACE}
	FO_HAVE_AGENT_CLIENT=${FO_HAVE_AGENT_CLIENT}
	FO_HAVE_AGENT_SERVER=${FO_HAVE_AGENT_SERVER}
	FO_HAVE_AGENT_MAPPER=${FO_HAVE_AGENT_MAPPER}
	FO_HAVE_AGENT_VIEWERS=${FO_HAVE_AGENT_VIEWERS}
	FO_HAVE_AGENT_BAKER=${FO_HAVE_AGENT_BAKER}
	FO_AGENT_CLIENT_SCOPES=${FO_AGENT_CLIENT_SCOPES}
	FO_AGENT_SERVER_SCOPES=${FO_AGENT_SERVER_SCOPES}
	FO_AGENT_MAPPER_SCOPES=${FO_AGENT_MAPPER_SCOPES}
	FO_AGENT_VIEWERS_SCOPES=${FO_AGENT_VIEWERS_SCOPES}
	FO_AGENT_BAKER_SCOPES=${FO_AGENT_BAKER_SCOPES})

if(FO_CODE_COVERAGE)
	SetValue(FO_COVERAGE_VARIANT "")

	if(MSVC)
		AddCompileOptionsList(/Od /Zi)
		AddLinkOptionsList(/PROFILE)

		if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			SetValue(FO_COVERAGE_VARIANT "ClangCl")
		else()
			SetValue(FO_COVERAGE_VARIANT "MSVC")
		endif()
	elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		AddCompileOptionsList(-O0 -fprofile-instr-generate -fcoverage-mapping)
		AddLinkOptionsList(-fprofile-instr-generate)
		SetValue(FO_COVERAGE_VARIANT "Clang")
	elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
		AddCompileOptionsList(-O0 --coverage)
		AddLinkOptionsList(--coverage)
		SetValue(FO_COVERAGE_VARIANT "GCC")
	else()
		AbortMessage("Code coverage is not configured for the selected compiler")
	endif()

	SetValue(FO_COVERAGE_OUTPUT
		"${FO_OUTPUT_PATH}/CodeCoverage/${FO_COVERAGE_VARIANT}/${FO_BUILD_PLATFORM}$<${expr_PrefixConfig}:-$<CONFIG>>")
endif()

# Output path
StatusMessage("Output path: ${FO_OUTPUT_PATH}")

if(NOT "${FO_BINARY_OUTPUT_POSTFIX}" STREQUAL "")
	StatusMessage("Binary output postfix: ${FO_BINARY_OUTPUT_POSTFIX}")
endif()

SetBinaryOutputPath(FO_CLIENT_OUTPUT Client)
SetBinaryOutputPath(FO_SERVER_OUTPUT Server)
SetBinaryOutputPath(FO_MAPPER_OUTPUT Mapper)
SetBinaryOutputPath(FO_ANIMATION_VIEWER_OUTPUT AnimationViewer)
SetBinaryOutputPath(FO_PARTICLE_VIEWER_OUTPUT ParticleViewer)
SetBinaryOutputPath(FO_GEOMETRY_VIEWER_OUTPUT GeometryViewer)
SetBinaryOutputPath(FO_ASCOMPILER_OUTPUT ASCompiler)
SetBinaryOutputPath(FO_BAKER_OUTPUT Baker)
SetBinaryOutputPath(FO_TESTS_OUTPUT Tests)

SetValue(FO_CONTRIBUTION_DIR ${CMAKE_CURRENT_SOURCE_DIR})
