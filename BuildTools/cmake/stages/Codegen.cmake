cmake_minimum_required(VERSION 3.22)

# === Stage: Codegen ===
# Auto-extracted from FinalizeGeneration.cmake by the staged-pipeline refactor.
# Add or override behaviour via AddStageHook(Codegen Pre|Post <macro-name>).

# Code generation
IncludeFile(FindPython3)
RequirePackage(Python3 REQUIRED COMPONENTS Interpreter)

SetValue(engineVersionRoot "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}")
include("${CMAKE_CURRENT_LIST_DIR}/../helpers/EngineVersion.cmake")
ReadEngineVersion("${engineVersionRoot}" FO_ENGINE_VERSION engineGitDependencies)
message(STATUS "FOnline Engine version: ${FO_ENGINE_VERSION}")

ComputeBakingConfigHash(FO_BAKING_CONFIG_HASH)
StatusMessage("Baking configuration: ${FO_BAKING_CONFIG_HASH}")

AppendList(FO_CODEGEN_COMMAND_ARGS -maincfg "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MAIN_CONFIG}")
AppendList(FO_CODEGEN_COMMAND_ARGS -buildhash "${FO_BUILD_HASH}")
AppendList(FO_CODEGEN_COMMAND_ARGS -genoutput "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource")
AppendList(FO_CODEGEN_COMMAND_ARGS -devname "${FO_DEV_NAME}")
AppendList(FO_CODEGEN_COMMAND_ARGS -nicename "${FO_NICE_NAME}")
AppendList(FO_CODEGEN_COMMAND_ARGS -embedded "${FO_EMBEDDED_DATA_CAPACITY}")

# Engine configuration macros, emitted into EngineConfig.gen.h instead of cluttering the compiler command
# line. The codegen args file is written with file(WRITE), which does not evaluate generator expressions, so
# resolve every value to a literal here.
# Scope: only value/shape config that is consumed *after* an engine header is included. The feature/backend
# toggles (FO_ENABLE_3D, FO_*_SCRIPTING, FO_*_PARTICLES) and per-config FO_DEBUG stay -D compiler defines — they gate whole
# files/headers and are evaluated before any engine header is pulled in (see Init.cmake).
if(FO_GEOMETRY STREQUAL "HEXAGONAL")
	SetValue(foGeometryValue 1)
elseif(FO_GEOMETRY STREQUAL "SQUARE")
	SetValue(foGeometryValue 2)
else()
	SetValue(foGeometryValue 0)
endif()

if(FO_MAP_WIDE_COORDS)
	SetValue(foMapWideCoordsValue 1)
else()
	SetValue(foMapWideCoordsValue 0)
endif()

if(FO_PERSISTENT_CRITTER_POSITION)
	SetValue(foPersistentCritterPositionValue 1)
else()
	SetValue(foPersistentCritterPositionValue 0)
endif()

if(FO_DISABLE_NAMESPACE)
	SetValue(foUseNamespaceValue 0)
else()
	SetValue(foUseNamespaceValue 1)
endif()

AppendList(FO_CODEGEN_COMMAND_ARGS
	-enginedefine "FO_BAKING_CONFIG_HASH=\"${FO_BAKING_CONFIG_HASH}\""
	-enginedefine "FO_MAIN_CONFIG=\"${FO_MAIN_CONFIG}\""
	-enginedefine "FO_GEOMETRY=${foGeometryValue}"
	-enginedefine "FO_MAP_HEX_WIDTH=${FO_MAP_HEX_WIDTH}"
	-enginedefine "FO_MAP_HEX_HEIGHT=${FO_MAP_HEX_HEIGHT}"
	-enginedefine "FO_MAP_CAMERA_ANGLE=${FO_MAP_CAMERA_ANGLE}"
	-enginedefine "FO_MAP_WIDE_COORDS=${foMapWideCoordsValue}"
	-enginedefine "FO_MAP_MAX_SIZE=${FO_MAP_MAX_SIZE}"
	-enginedefine "FO_EFFECT_SCRIPT_VALUES=${FO_EFFECT_SCRIPT_VALUES}"
	-enginedefine "FO_EFFECT_MAX_PASSES=${FO_EFFECT_MAX_PASSES}"
	-enginedefine "FO_MODEL_LAYERS_COUNT=${FO_MODEL_LAYERS_COUNT}"
	-enginedefine "FO_MODEL_MAX_TEXTURES=${FO_MODEL_MAX_TEXTURES}"
	-enginedefine "FO_MODEL_MAX_BONES=${FO_MODEL_MAX_BONES}"
	-enginedefine "FO_MODEL_BONES_PER_VERTEX=${FO_MODEL_BONES_PER_VERTEX}"
	-enginedefine "FO_STRING_INLINE_CAPACITY=${FO_STRING_INLINE_CAPACITY}"
	-enginedefine "FO_MAX_CALL_ARGS=${FO_MAX_CALL_ARGS}"
	-enginedefine "FO_NO_EXTRA_ASSERTS=0"
	-enginedefine "FO_USE_NAMESPACE=${foUseNamespaceValue}"
	-enginedefine "FO_PERSISTENT_CRITTER_POSITION=${foPersistentCritterPositionValue}"
	-enginedefine "FO_NO_TEXTURE_LOOKUP=0"
	-enginedefine "FO_DIRECT_SPRITES_DRAW=0"
	-enginedefine "FO_RENDER_32BIT_INDEX=0")

# The baker builds native script libraries with the toolchain of this engine build unless the project names its own.
# C++ modules build only with Ninja and Visual Studio generators, so another generator hands the libraries to Ninja
if(FO_NATIVE_SCRIPTING)
	if(CMAKE_GENERATOR MATCHES "^Visual Studio")
		SetValue(foNativeScriptGenerator "${CMAKE_GENERATOR}")
		SetValue(foNativeScriptPlatform "${CMAKE_GENERATOR_PLATFORM}")
		SetValue(foNativeScriptToolset "${CMAKE_GENERATOR_TOOLSET}")
		SetValue(foNativeScriptCxxCompiler "")
		SetValue(foNativeScriptMakeProgram "")
	elseif(CMAKE_GENERATOR MATCHES "^Ninja")
		SetValue(foNativeScriptGenerator "${CMAKE_GENERATOR}")
		SetValue(foNativeScriptPlatform "")
		SetValue(foNativeScriptToolset "")
		SetValue(foNativeScriptCxxCompiler "${CMAKE_CXX_COMPILER}")
		SetValue(foNativeScriptMakeProgram "${CMAKE_MAKE_PROGRAM}")
	else()
		find_program(FO_NATIVE_SCRIPT_NINJA NAMES ninja ninja-build)

		if(NOT FO_NATIVE_SCRIPT_NINJA AND FO_BUILD_BAKER)
			AbortMessage("Native script libraries need Ninja to build C++ modules, which the '${CMAKE_GENERATOR}' generator cannot build; install Ninja or configure with a Ninja or Visual Studio generator")
		endif()

		SetValue(foNativeScriptGenerator "Ninja")
		SetValue(foNativeScriptPlatform "")
		SetValue(foNativeScriptToolset "")
		SetValue(foNativeScriptCxxCompiler "${CMAKE_CXX_COMPILER}")
		SetValue(foNativeScriptMakeProgram "${FO_NATIVE_SCRIPT_NINJA}")
	endif()

	AppendList(FO_CODEGEN_COMMAND_ARGS
		-enginedefine "FO_NATIVE_SCRIPT_CMAKE_COMMAND=\"${CMAKE_COMMAND}\""
		-enginedefine "FO_NATIVE_SCRIPT_CMAKE_GENERATOR=\"${foNativeScriptGenerator}\""
		-enginedefine "FO_NATIVE_SCRIPT_CMAKE_PLATFORM=\"${foNativeScriptPlatform}\""
		-enginedefine "FO_NATIVE_SCRIPT_CMAKE_TOOLSET=\"${foNativeScriptToolset}\""
		-enginedefine "FO_NATIVE_SCRIPT_CMAKE_MAKE_PROGRAM=\"${foNativeScriptMakeProgram}\""
		-enginedefine "FO_NATIVE_SCRIPT_CXX_COMPILER=\"${foNativeScriptCxxCompiler}\"")
endif()

AppendList(FO_CODEGEN_META_SOURCE
    ${FO_SOURCE_META_FILES})

foreach(entry ${FO_CODEGEN_META_SOURCE})
    AppendList(FO_CODEGEN_COMMAND_ARGS -meta ${entry})
endforeach()

foreach(entry ${FO_ADDED_COMMON_HEADERS})
    AppendList(FO_CODEGEN_COMMAND_ARGS -commonheader ${entry})
endforeach()

AppendList(FO_CODEGEN_OUTPUT
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/EngineConfig.gen.h"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/EmbeddedResources.gen.inc"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/InternalConfig.gen.inc"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-Server.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-Client.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-Mapper.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-ServerStub.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-ClientStub.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/MetadataRegistration-MapperStub.gen.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/GenericCode-Common.gen.cpp")

SetValue(codegenArgsPath "${CMAKE_CURRENT_BINARY_DIR}/codegen-args.txt")
string(JOIN "\n" codegenArgsContent ${FO_CODEGEN_COMMAND_ARGS})
string(APPEND codegenArgsContent "\n")

if(EXISTS "${codegenArgsPath}")
    file(READ "${codegenArgsPath}" previousCodegenArgsContent)
endif()
if(NOT EXISTS "${codegenArgsPath}" OR NOT codegenArgsContent STREQUAL previousCodegenArgsContent)
    FileWrite("${codegenArgsPath}" "${codegenArgsContent}")
endif()

SetValue(FO_CODEGEN_COMMAND
    ${Python3_EXECUTABLE}
    "${FO_CODEGEN_SCRIPT}"
    "@${CMAKE_CURRENT_BINARY_DIR}/codegen-args.txt")
SetValue(codegenStampPath "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/CodeGenTouch")
SetValue(codegenArgsArgument "@${codegenArgsPath}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/../helpers/EnsureCodegenOutputs.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/EnsureCodegenOutputs.cmake" @ONLY)

SetValue(codegenTouchCommand
    ${CMAKE_COMMAND}
    -E touch
    "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/CodeGenTouch")

# The Engine's tracked dirty state can change without touching metadata or Git refs. Only a change
# of the reported revision updates this input, so repeated builds skip the full generator
set(engineRevisionPath "")
if(EXISTS "${engineVersionRoot}/.git")
    set(engineRevisionPath "${CMAKE_CURRENT_BINARY_DIR}/codegen-engine-revision.txt")
    AddCommandTarget(CodeGenerationRevision
        COMMAND_ARGS
        BYPRODUCTS "${engineRevisionPath}"
        COMMAND ${CMAKE_COMMAND} "-DPython3_EXECUTABLE=${Python3_EXECUTABLE}"
            "-DengineRoot=${engineVersionRoot}" "-DrevisionPath=${engineRevisionPath}"
            -P "${CMAKE_CURRENT_LIST_DIR}/../helpers/EngineVersion.cmake"
        VERBATIM)
endif()

AddCustomCommand(OUTPUT "${codegenStampPath}"
    BYPRODUCTS ${FO_CODEGEN_OUTPUT}
    COMMAND ${FO_CODEGEN_COMMAND}
    COMMAND ${codegenTouchCommand}
    DEPENDS ${FO_CODEGEN_SCRIPT} ${FO_CODEGEN_META_SOURCE} "${codegenArgsPath}"
        "${engineVersionRoot}/VERSION" "${engineVersionRoot}/BuildTools/engine_version.py"
        ${engineGitDependencies} ${FO_GIT_DEPENDENCIES} ${engineRevisionPath}
    VERBATIM
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Code generation")

AddCommandTarget(CodeGeneration
    COMMAND_ARGS COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/EnsureCodegenOutputs.cmake" VERBATIM
    DEPENDS "${codegenStampPath}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
AppendList(FO_GEN_DEPENDENCIES CodeGeneration)

AddCommandTarget(ForceCodeGeneration
    COMMAND_ARGS
    COMMAND ${FO_CODEGEN_COMMAND}
    COMMAND ${codegenTouchCommand}
    VERBATIM
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

if(engineRevisionPath)
    add_dependencies(CodeGeneration CodeGenerationRevision)
    add_dependencies(ForceCodeGeneration CodeGenerationRevision)
endif()

# The interop shim table is generated here rather than in ThirdParty because it needs the Python
# interpreter this stage resolves, while the archives it reads come from the Managed runtime setup
if(FO_MANAGED_SCRIPTING)
    SetValue(FO_MANAGED_PINVOKE_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/generate_pinvoke_table.py")

    # The archives carry target objects, so the reader must be the target toolchain's nm. Most toolchains
    # set CMAKE_NM; the Emscripten one does not, and only its own llvm-nm understands wasm objects
    if(CMAKE_NM)
        SetValue(FO_MANAGED_NM "${CMAKE_NM}")
    elseif(FO_WEB)
        SetValue(FO_MANAGED_NM "$ENV{EMSDK}/upstream/bin/llvm-nm")
    else()
        # MSVC ships no nm, so the search also covers the LLVM the Visual Studio installer places beside
        # the toolset and a standalone LLVM install
        find_program(FO_MANAGED_NM
            NAMES llvm-nm nm
            HINTS
                "$ENV{VCINSTALLDIR}/Tools/Llvm/x64/bin"
                "$ENV{VCINSTALLDIR}/Tools/Llvm/bin"
                "$ENV{ProgramFiles}/LLVM/bin"
                "$ENV{ProgramW6432}/LLVM/bin")
    endif()

    if(NOT FO_MANAGED_NM OR NOT EXISTS "${FO_MANAGED_NM}")
        AbortMessage("Symbol reader for the Managed interop shim table not found. Install LLVM (llvm-nm) or the Visual Studio \"C++ Clang tools for Windows\" component, or set FO_MANAGED_NM")
    endif()

    # Xcode needs one source path for all configurations. FO_DEBUG and the Mono configuration
    # select the same runtime through expr_DebugBuild
    set(pinvokeSource "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/ManagedPInvokeTable.gen.cpp")
    set(pinvokeTemplate "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/ManagedPInvokeTable.cpp.in")
    file(CONFIGURE OUTPUT "${pinvokeTemplate}"
        CONTENT [=[#if FO_DEBUG
#include "ManagedPInvokeTable.Debug.gen.inc"
#else
#include "ManagedPInvokeTable.Release.gen.inc"
#endif
]=] @ONLY)
    AddCustomCommand(OUTPUT "${pinvokeSource}"
        COMMAND ${CMAKE_COMMAND} -E copy "${pinvokeTemplate}" "${pinvokeSource}"
        DEPENDS "${pinvokeTemplate}"
        VERBATIM)

    set(pinvokeTable "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/ManagedPInvokeTable.${FO_MONO_CONFIGURATION}.gen.inc")
    AddCustomCommand(OUTPUT "${pinvokeTable}"
        COMMAND ${Python3_EXECUTABLE}
            "${FO_MANAGED_PINVOKE_SCRIPT}"
            --nm "${FO_MANAGED_NM}"
            --output "${pinvokeTable}"
            ${FO_MANAGED_PINVOKE_ARGS}
        DEPENDS "${FO_MANAGED_PINVOKE_SCRIPT}" "${FO_MANAGED_NM}" ${FO_MANAGED_SHIM_ARCHIVES}
        VERBATIM
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generate Managed interop shim table")

    AddCommandTarget(ManagedPInvokeTable
        DEPENDS "${pinvokeSource}" "${pinvokeTable}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    # Ordered against the runtime setup as a target, not by depending on its marker file: a second
    # DEPENDS on that output duplicates the rule and races two dotnet/runtime builds in one tree
    AddDependencies(ManagedPInvokeTable SetupManagedRuntime)
    AppendList(FO_GEN_DEPENDENCIES ManagedPInvokeTable)
endif()
