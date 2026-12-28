include_guard()

# Quiet all non-error messages instead ourself
function(message mode)
	if(${mode} STREQUAL "FATAL_ERROR")
		_message(FATAL_ERROR ${ARGN})
	elseif(${mode} STREQUAL "SEND_ERROR")
		_message(SEND_ERROR ${ARGN})
	elseif(FO_VERBOSE_BUILD)
		_message(${mode} ${ARGN})
	endif()
endfunction()

# Arguments are joined one by one: expanding ARGN would split a quoted text at its semicolons
function(StatusMessage)
	set(text "")
	set(argIndex 0)
	while(argIndex LESS ARGC)
		string(APPEND text "${ARGV${argIndex}}")
		math(EXPR argIndex "${argIndex} + 1")
	endwhile()

	_message(STATUS "${text}")
endfunction()

function(AbortMessage)
	set(text "")
	set(argIndex 0)
	while(argIndex LESS ARGC)
		string(APPEND text "${ARGV${argIndex}}")
		math(EXPR argIndex "${argIndex} + 1")
	endwhile()

	_message(FATAL_ERROR "${text}")
endfunction()

# Skip all install rules
function(install)
endfunction()

function(export)
endfunction()

set(CMAKE_SKIP_INSTALL_RULES ON CACHE BOOL "Forced by FOnline" FORCE)

# Disable warnings in third-party libs
function(DisableLibWarnings)
	foreach(lib ${ARGV})
		# -w suppresses ordinary warnings, but Clang 20+ promoted several legacy-C diagnostics to errors BY DEFAULT
		# (the C23 transition); -w does not downgrade those, so vendored C code (LibreSSL, mongo-c, ...) would fail to
		# build under clang/clang-cl. Demote that family back to warnings (then -w hides them) so third-party stays
		# silent on every toolchain.
		# Every flag below is a C/CXX compiler flag, so it is gated on $<COMPILE_LANGUAGE:C,CXX>. Without that gate the
		# flags also reach ASM_MASM sources (e.g. AngelScript's as_callfunc_x64_msvc_asm.asm under clang-cl), and the
		# MASM assembler (llvm-ml) rejects the warning flags with "ignoring unsupported 'w'/'W' option" — a warning that
		# our own warning-silencing was the sole cause of. Keeping the gate makes vendored ASM assemble cleanly while the
		# C/CXX warning suppression is unchanged
		target_compile_options(${lib} PRIVATE
			$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:GNU>>>:-w>
			$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>>:-Wno-error=incompatible-pointer-types
				-Wno-error=incompatible-function-pointer-types
				-Wno-error=int-conversion
				-Wno-error=implicit-function-declaration
				-Wno-error=implicit-int>
			# UBSan's -fsanitize=function (part of -fsanitize=undefined) flags calls made through a generic /
			# mismatched function-pointer type as undefined behaviour. Several vendored libraries do this by design
			# (AngelScript's whole script-call dispatch invokes registered C functions through bool(*)(void*,void*)
			# and friends; mongo-c/zlib-style C callbacks do the same), so it is a third-party idiom, not a bug in
			# our code. Exclude vendored libs from this one check on the San_Undefined configs; every other UBSan
			# check stays active, and the flag is a harmless no-op on non-sanitizer builds.
			#
			# -fsanitize=alignment is excluded for the same reason — but ONLY genuine third-party packing remains here:
			#   * SQLite (the embedded DB) casts page-cache bytes to its own record/page structs by design; fixing it
			#     would mean rewriting a vendored amalgamation we do not own.
			#   * AngelScript packs pointer-sized asPWORD operands into its asDWORD[] (4-byte) bytecode buffer at 4-byte
			#     slots by design (asBC_PTRARG/asBC_QWORDARG = `*(asPWORD*)((asDWORD*)bc+1)`, plus the serializer's
			#     WriteByteCode/ReadByteCode pointer operands), ~136 sites — upstream bytecode encoding, not our patches.
			# Both are correct on every architecture the engine targets; this is third-party design, not a bug in our
			# code, so vendored libs are excused from the alignment check. NOTE: the FOnline-side AngelScript value-type
			# alignment (8-byte value types / primitives / handles on the VM stack, init-list buffers, return slots) was
			# fixed at the SOURCE — our own code (Engine/Source/...) reports 0 alignment errors with this exclusion off.
			#
			# -fsanitize=pointer-overflow is excluded for the same reason, and again ONLY third-party VM design remains:
			# AngelScript's bytecode interpreter addresses a local variable as `framePointer - unsignedVariableOffset`
			# (asBC_GETOBJREF/asBC_GETREF: `*(asPWORD**)a = *(asPWORD**)(l_fp - *a)` at as_context.cpp), so the offset is
			# subtracted from the frame pointer as an unsigned value. UBSan's pointer-overflow check reports that as
			# "subtraction of unsigned offset overflowed" even though the result stays inside the VM stack frame — upstream
			# interpreter addressing, correct on every target architecture, not our patch. A full gameplay San_Undefined
			# run reports this at exactly one site (the AngelScript VM) and 0 pointer-overflow sites in Engine/Source, so
			# keeping the check active for our own code (this exclusion is vendored-libs-only) loses no coverage
			#
			# -fsanitize=shift-base is excluded for the same reason, and again for vendored design only: libvorbis packs
			# a bark-band pair into one int as `((lo-1)<<16)+(hi-1)` (psy.c), so the first band shifts -1 left and reads
			# back with an arithmetic >>16. Shifting a negative value is UB by the letter of C, correct on every
			# two's-complement target the engine builds for, and the encoder reaches it on the first Ogg bake. The
			# shift-exponent check stays on everywhere, and our own code is unaffected by this exclusion
			$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:GNU>>,$<CONFIG:San_Undefined,San_Address_Undefined>>:-fno-sanitize=function$<COMMA>alignment$<COMMA>pointer-overflow$<COMMA>shift-base>
			#
			# Coverage reports exclude vendored sources, so they are not instrumented. Besides the cost, one unreadable mapping
			# makes llvm-cov reject the whole binary: Clang 20 and newer write such a mapping for FreeType's ftbase.c
			$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<BOOL:${FO_CODE_COVERAGE}>,$<CXX_COMPILER_ID:Clang,AppleClang>,$<NOT:$<BOOL:${MSVC}>>>:-fno-profile-instr-generate
				-fno-coverage-mapping>
			$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<CXX_COMPILER_ID:MSVC>>:/W0>)
	endforeach()
endfunction()

# Every warning of an own target is an error, so a diagnostic is either fixed or not enabled. The flags are set per
# target: vendored targets never receive them, and their headers arrive through AddSystemIncludeDirectories
function(EnableSourceWarnings target)
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		set(warnings ${FO_CLANG_SOURCE_WARNINGS})
	elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		set(warnings ${FO_GCC_SOURCE_WARNINGS})
	elseif(MSVC)
		set(warnings ${FO_MSVC_SOURCE_WARNINGS})
	else()
		AbortMessage("No warning set for compiler ${CMAKE_CXX_COMPILER_ID}")
	endif()

	target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${warnings}>")
endfunction()

# UBSan checks outside -fsanitize=undefined. Division by zero is defined for IEEE floats, and vendored code relies on it,
# but in own code it is a missed case; local-bounds covers the pointer arithmetic that the array check does not follow.
# The fuzzer grows its inputs by the coverage of the same code
function(EnableSourceSanitizers target)
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
		target_compile_options(${target} PRIVATE
			$<$<CONFIG:San_Undefined,San_Address_Undefined>:-fsanitize=float-divide-by-zero$<COMMA>local-bounds>
			$<$<BOOL:${FO_FUZZING}>:-fsanitize=fuzzer-no-link>)
	endif()
endfunction()

macro(AddCompileOptionsCCXX)
	foreach(option ${ARGV})
		add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:${option}>)
	endforeach()
endmacro()

macro(AddCompileOptionsList)
	foreach(option ${ARGN})
		AddCompileOptionsCCXX(${option})
	endforeach()
endmacro()

macro(AddLinkOptionsList)
	foreach(option ${ARGN})
		add_link_options(${option})
	endforeach()
endmacro()

macro(AddCompileDefinitionsList)
	add_compile_definitions(${ARGN})
endmacro()

macro(SetTargetsFolder folder)
	if(ARGN)
		set_property(TARGET ${ARGN} PROPERTY FOLDER "${folder}")
	endif()
endmacro()

macro(AddSubdirectory sourceDir)
	set(_fo_add_subdirectory_binary_dir "")
	set(_fo_add_subdirectory_folder "")
	set(_fo_add_subdirectory_extra_args "")
	set(_fo_add_subdirectory_args ${ARGN})

	if(_fo_add_subdirectory_args)
		ListGet(_fo_add_subdirectory_args 0 _fo_add_subdirectory_first_arg)

		if(NOT _fo_add_subdirectory_first_arg STREQUAL "EXCLUDE_FROM_ALL" AND
			NOT _fo_add_subdirectory_first_arg STREQUAL "SYSTEM" AND
			NOT _fo_add_subdirectory_first_arg STREQUAL "FOLDER")
			ListPopFront(_fo_add_subdirectory_args _fo_add_subdirectory_binary_dir)
		endif()
	endif()

	while(_fo_add_subdirectory_args)
		ListPopFront(_fo_add_subdirectory_args _fo_add_subdirectory_arg)

		if(_fo_add_subdirectory_arg STREQUAL "FOLDER")
			if(NOT _fo_add_subdirectory_args)
				AbortMessage("AddSubdirectory expects folder name after FOLDER")
			endif()

			ListPopFront(_fo_add_subdirectory_args _fo_add_subdirectory_folder)
		elseif(_fo_add_subdirectory_arg STREQUAL "EXCLUDE_FROM_ALL" OR _fo_add_subdirectory_arg STREQUAL "SYSTEM")
			AppendList(_fo_add_subdirectory_extra_args ${_fo_add_subdirectory_arg})
		else()
			AbortMessage("AddSubdirectory got unexpected argument ${_fo_add_subdirectory_arg}")
		endif()
	endwhile()

	if(NOT _fo_add_subdirectory_folder STREQUAL "")
		set(_fo_prev_folder "${CMAKE_FOLDER}")
		set(CMAKE_FOLDER "${_fo_add_subdirectory_folder}")
	endif()

	if(NOT _fo_add_subdirectory_binary_dir STREQUAL "")
		add_subdirectory("${sourceDir}" "${_fo_add_subdirectory_binary_dir}" ${_fo_add_subdirectory_extra_args})
	else()
		add_subdirectory("${sourceDir}" ${_fo_add_subdirectory_extra_args})
	endif()

	if(NOT _fo_add_subdirectory_folder STREQUAL "")
		set(CMAKE_FOLDER "${_fo_prev_folder}")
	endif()
endmacro()

macro(AddIncludeDirectories)
	foreach(dir ${ARGN})
		include_directories("${dir}")
	endforeach()
endmacro()

# Headers of vendored libraries: own sources include them, but their warnings are not ours to fix
macro(AddSystemIncludeDirectories)
	foreach(dir ${ARGN})
		include_directories(SYSTEM "${dir}")
	endforeach()
endmacro()

macro(AddLinkDirectories)
	foreach(dir ${ARGN})
		link_directories("${dir}")
	endforeach()
endmacro()

macro(SetDefaultVariables defaultValue)
	foreach(var ${ARGN})
		set(${var} "${defaultValue}")
	endforeach()
endmacro()

macro(SetOptionValues)
	set(optionArgs "${ARGN}")
	ListLength(optionArgs optionArgsCount)
	MathExpr(optionArgsRemainder "${optionArgsCount} % 2")

	if(NOT optionArgsRemainder EQUAL 0)
		AbortMessage("SetOptionValues expects pairs of arguments")
	endif()

	while(optionArgs)
		ListPopFront(optionArgs optionName optionValue)
		RecordProjectOptionName(SetOptionValues "${optionName}")
		set(_soptShadow "_FO_OPTION_DEFAULT_${optionName}")
		get_property(_soptHasCache CACHE ${optionName} PROPERTY VALUE SET)
		get_property(_soptCacheType CACHE ${optionName} PROPERTY TYPE)

		# Shadow default: if the current cache value differs from the default we last applied, the value
		# was explicitly overridden (-D / preset cacheVariables / gui) -> keep it. On a first configure,
		# untyped -D / preset cache entries have no shadow yet, so preserve those as initial overrides too.
		# Otherwise (unset, or still our default) -> (re)apply the current cmake-file default with FORCE.
		# This keeps the cmake file authoritative against stale-cache drift (e.g. FO_EFFECT_SCRIPT_VALUES no
		# longer sticks at an old number) while still honoring real overrides
		if(DEFINED ${optionName} AND DEFINED ${_soptShadow} AND NOT "${${optionName}}" STREQUAL "${${_soptShadow}}")
			set(_soptResolved "${${optionName}}")
		elseif(_soptHasCache AND _soptCacheType STREQUAL "UNINITIALIZED" AND NOT DEFINED ${_soptShadow})
			set(_soptResolved "${${optionName}}")
		else()
			set(_soptResolved "${optionValue}")
		endif()

		string(TOUPPER "${_soptResolved}" _soptUpper)
		if(_soptUpper STREQUAL "ON" OR _soptUpper STREQUAL "OFF" OR _soptUpper STREQUAL "TRUE" OR
			_soptUpper STREQUAL "FALSE" OR _soptUpper STREQUAL "YES" OR _soptUpper STREQUAL "NO" OR
			_soptUpper STREQUAL "1" OR _soptUpper STREQUAL "0")
			set(${optionName} ${_soptResolved} CACHE BOOL "Forced by FOnline (override via -D / preset / gui)" FORCE)
		else()
			set(${optionName} "${_soptResolved}" CACHE STRING "Forced by FOnline (override via -D / preset / gui)" FORCE)
		endif()

		set(${_soptShadow} "${optionValue}" CACHE INTERNAL "Last FOnline-applied default for ${optionName}")
		set(${optionName} "${_soptResolved}")
	endwhile()

	unset(_soptShadow)
	unset(_soptHasCache)
	unset(_soptCacheType)
	unset(_soptResolved)
	unset(_soptUpper)
endmacro()

# Force-set a list of CMake cache variables, auto-detecting BOOL vs STRING entries:
# values matching CMake's boolean spellings (ON/OFF/TRUE/FALSE/YES/NO/1/0,
# case-insensitive) become CACHE BOOL, everything else CACHE STRING. Empty string
# is treated as STRING (so OPENSSL_INCLUDE_DIR="" stays a path setting).
macro(SetCacheValues)
	set(optionArgs "${ARGN}")
	ListLength(optionArgs optionArgsCount)
	MathExpr(optionArgsRemainder "${optionArgsCount} % 2")

	if(NOT optionArgsRemainder EQUAL 0)
		AbortMessage("SetCacheValues expects pairs of arguments")
	endif()

	while(optionArgs)
		ListPopFront(optionArgs optionName optionValue)
		string(TOUPPER "${optionValue}" _setCacheValueUpper)

		if(_setCacheValueUpper STREQUAL "ON" OR
			_setCacheValueUpper STREQUAL "OFF" OR
			_setCacheValueUpper STREQUAL "TRUE" OR
			_setCacheValueUpper STREQUAL "FALSE" OR
			_setCacheValueUpper STREQUAL "YES" OR
			_setCacheValueUpper STREQUAL "NO" OR
			_setCacheValueUpper STREQUAL "1" OR
			_setCacheValueUpper STREQUAL "0")
			set(${optionName} ${optionValue} CACHE BOOL "Forced by FOnline" FORCE)
		else()
			set(${optionName} "${optionValue}" CACHE STRING "Forced by FOnline" FORCE)
		endif()

		set(${optionName} "${optionValue}")
	endwhile()

	unset(_setCacheValueUpper)
endmacro()

macro(AddConfiguration name parent)
	StringToUpper(${name} nameUpper)
	StringToUpper(${parent} parentUpper)

	AppendList(FO_CONFIGURATION_TYPES ${name})

	if(FO_MULTICONFIG)
		set(
			CMAKE_CONFIGURATION_TYPES
			"${CMAKE_CONFIGURATION_TYPES};${name}"
			CACHE STRING "Forced by FOnline" FORCE)
	endif()

	CopyConfigurationType(${parent} ${name})
endmacro()

macro(ResolveContributedFiles)
	set(resolvedFiles "")

	foreach(file ${ARGN})
		FileGlob(globFiles LIST_DIRECTORIES TRUE "${FO_CONTRIBUTION_DIR}/${file}")

		foreach(globFile ${globFiles})
			GetFilenameComponent(globFile ${globFile} ABSOLUTE)
			AppendList(resolvedFiles ${globFile})
		endforeach()
	endforeach()
endmacro()

macro(AddEngineSource target)
	ResolveContributedFiles(${ARGN})

	foreach(resolvedFile ${resolvedFiles})
		StatusMessage("Add engine source (${target}): ${resolvedFile}")
		AppendList(FO_${target}_SOURCE ${resolvedFile})
		AppendList(FO_SOURCE_META_FILES ${resolvedFile})

		StringRegexMatch("[.]h$" isHeader "${resolvedFile}")

		if(${target} STREQUAL "COMMON" AND isHeader)
			AppendList(FO_ADDED_COMMON_HEADERS ${resolvedFile})
		endif()
	endforeach()
endmacro()

macro(AddNativeIncludeDir)
	if(FO_NATIVE_SCRIPTING)
		foreach(dir ${ARGN})
			StatusMessage("Add native include dir: ${FO_CONTRIBUTION_DIR}/${dir}")
			AddIncludeDirectories("${FO_CONTRIBUTION_DIR}/${dir}")
		endforeach()
	endif()
endmacro()

macro(AddEngineSources)
	set(sourceArgs ${ARGN})
	ListLength(sourceArgs sourceArgsCount)
	MathExpr(sourceArgsRemainder "${sourceArgsCount} % 2")

	if(NOT sourceArgsRemainder EQUAL 0)
		AbortMessage("AddEngineSources expects pairs of arguments")
	endif()

	while(sourceArgs)
		ListPopFront(sourceArgs sourceTarget sourcePath)
		AddEngineSource(${sourceTarget} ${sourcePath})
	endwhile()
endmacro()


macro(CreatePackage package)
	AppendList(FO_PACKAGES ${package})
	set(Package_${package}_Config "")
	set(Package_${package}_Parts "")
	set(Package_${package}_IncludeSourceGlobs "")
	set(Package_${package}_IncludeTargetPaths "")
endmacro()

macro(AddToPackage package binary platform arch packType)
	set(addToPackageCustomConfig "")
	set(addToPackageBinaryOutputPostfix "")

	if(${ARGC} GREATER 5)
		set(addToPackageCustomConfig "${ARGV5}")
	endif()

	if(${ARGC} GREATER 6)
		set(addToPackageBinaryOutputPostfix "${ARGV6}")
	endif()

	AppendList(Package_${package}_Parts "${binary},${platform},${arch},${packType},${addToPackageCustomConfig},${addToPackageBinaryOutputPostfix}")
endmacro()

macro(AddIncludeToPackage package sourceGlob targetPath)
	AppendList(Package_${package}_IncludeSourceGlobs "${sourceGlob}")
	AppendList(Package_${package}_IncludeTargetPaths "${targetPath}")
endmacro()

macro(AddPackageOption package optionName optionValue)
	set(Package_${package}_Option_${optionName} "${optionValue}")
endmacro()

macro(DefinePackage package)
	CreatePackage(${package})
	set(packageArgs "${ARGN}")

	while(packageArgs)
		ListPopFront(packageArgs packageKeyword)

		if(packageKeyword STREQUAL "CONFIG")
			if(NOT packageArgs)
				AbortMessage("DefinePackage ${package} CONFIG expects a value")
			endif()

			ListPopFront(packageArgs packageConfig)
			set(Package_${package}_Config "${packageConfig}")
		elseif(packageKeyword STREQUAL "BINARY")
			ListLength(packageArgs packageArgsCount)
			if(packageArgsCount LESS 4)
				AbortMessage("DefinePackage ${package} BINARY expects target, platform, arch, and pack type")
			endif()

			ListPopFront(packageArgs binary platform arch packType)
			set(binaryOutputPostfix "")

			if(packageArgs)
				ListGet(packageArgs 0 binaryOption)

				if(binaryOption STREQUAL "POSTFIX")
					ListLength(packageArgs packageArgsCount)
					if(packageArgsCount LESS 2)
						AbortMessage("DefinePackage ${package} BINARY POSTFIX expects a value")
					endif()

					ListPopFront(packageArgs binaryOption binaryOutputPostfix)
				endif()
			endif()

			AddToPackage(${package} ${binary} ${platform} ${arch} ${packType} "" "${binaryOutputPostfix}")
		elseif(packageKeyword STREQUAL "INCLUDE")
			ListLength(packageArgs packageArgsCount)
			if(packageArgsCount LESS 2)
				AbortMessage("DefinePackage ${package} INCLUDE expects source path glob and target path")
			endif()

			ListPopFront(packageArgs includeSourceGlob includeTargetPath)
			AddIncludeToPackage(${package} "${includeSourceGlob}" "${includeTargetPath}")
		elseif(packageKeyword STREQUAL "OPTION")
			ListLength(packageArgs packageArgsCount)
			if(packageArgsCount LESS 2)
				AbortMessage("DefinePackage ${package} OPTION expects name and value")
			endif()

			ListPopFront(packageArgs optionName optionValue)
			AddPackageOption(${package} ${optionName} "${optionValue}")
		else()
			AbortMessage("DefinePackage ${package} got unexpected keyword: ${packageKeyword}")
		endif()
	endwhile()

	if("${Package_${package}_Config}" STREQUAL "")
		AbortMessage("DefinePackage ${package} requires CONFIG")
	endif()
endmacro()

macro(EnableCoreLibraryIfAny outputVar)
	foreach(condition ${ARGN})
		if(${condition})
			set(${outputVar} ON)
			break()
		endif()
	endforeach()
endmacro()

macro(AddNativeOptimizationFlags)
	AddCompileOptionsCCXX($<${expr_DebugInfo}:-g>)
	AddCompileOptionsCCXX($<${expr_FullOptimization}:-O3>)
	AddCompileOptionsCCXX($<${expr_FullOptimization}:-flto>)
	add_link_options($<${expr_FullOptimization}:-flto>)
endmacro()

macro(SetBinaryOutputPath outputVar targetName)
	set(_fo_binary_output_postfix "")
	if(NOT "${FO_BINARY_OUTPUT_POSTFIX}" STREQUAL "")
		set(_fo_binary_output_postfix "-${FO_BINARY_OUTPUT_POSTFIX}")
	endif()

	set(
		${outputVar}
		"${FO_OUTPUT_PATH}/Binaries/${targetName}-${FO_BUILD_PLATFORM}$<${expr_PrefixConfig}:-$<CONFIG>>${_fo_binary_output_postfix}")
endmacro()

macro(WriteBuildHash target)
	if(NOT FO_BUILD_LIBRARY)
		GetTargetProperty(outputDir ${target} RUNTIME_OUTPUT_DIRECTORY)
	else()
		GetTargetProperty(outputDir ${target} LIBRARY_OUTPUT_DIRECTORY)
	endif()

	# Late Visual Studio regeneration must update the value without reloading project arguments
	set(buildHashInputFile "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.build-hash-input.txt")
	if(EXISTS "${buildHashInputFile}")
		file(READ "${buildHashInputFile}" previousBuildHash)
	endif()
	if(NOT EXISTS "${buildHashInputFile}" OR NOT "${FO_BUILD_HASH}" STREQUAL "${previousBuildHash}")
		file(WRITE "${buildHashInputFile}" "${FO_BUILD_HASH}")
	endif()

	set(buildHashCommand
		${CMAKE_COMMAND}
		"-DHASH_FILE=${outputDir}/${target}.build-hash"
		"-DBUILD_HASH_INPUT_FILE=${buildHashInputFile}"
		-P "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/WriteBuildHash.cmake")
	set(removeBuildHashCommand
		${CMAKE_COMMAND}
		-E remove -f "${outputDir}/${target}.build-hash")

	AddCustomCommand(TARGET ${target} PRE_BUILD
		COMMAND ${removeBuildHashCommand} VERBATIM)
	AddCustomCommand(TARGET ${target} POST_BUILD
		COMMAND ${buildHashCommand} VERBATIM)
endmacro()

macro(SetBuildPlatformInfo buildPlatform monoOs monoArch)
	set(FO_BUILD_PLATFORM "${buildPlatform}")
	set(FO_MONO_OS "${monoOs}")
	set(FO_MONO_ARCH "${monoArch}")
endmacro()

macro(FindAndAppendLibraries outputVar)
	foreach(libraryName ${ARGN})
		FindLibrary(foundLibrary ${libraryName})
		AppendList(${outputVar} ${foundLibrary})
		unset(foundLibrary)
	endforeach()
endmacro()

macro(RequireNonEmptyVariables)
	foreach(var ${ARGN})
		if("${${var}}" STREQUAL "")
			AbortMessage("${var} not specified")
		endif()
	endforeach()
endmacro()

macro(DetectProcessorArchitecture outputVar processorName)
	if("${${processorName}}" STREQUAL "AMD64" OR "${${processorName}}" STREQUAL "x86_64")
		set(${outputVar} "x64")
	elseif("${${processorName}}" STREQUAL "i386" OR
		"${${processorName}}" STREQUAL "i486" OR
		"${${processorName}}" STREQUAL "i586" OR
		"${${processorName}}" STREQUAL "i686")
		set(${outputVar} "x86")
	elseif("${${processorName}}" STREQUAL "armv7-a")
		set(${outputVar} "arm")
	elseif("${${processorName}}" STREQUAL "aarch64")
		set(${outputVar} "arm64")
	else()
		set(${outputVar} ${${processorName}})
	endif()
endmacro()

macro(AddStaticThirdPartyLibrary target)
	set(options)
	set(oneValueArgs SOURCE_LIST APPEND_TO)
	set(multiValueArgs INCLUDE_DIRS LINK_LIBS)
	ParseArguments(STATIC_LIB "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	StatusMessage("+ ${target}")

	if(STATIC_LIB_INCLUDE_DIRS)
		AddSystemIncludeDirectories(${STATIC_LIB_INCLUDE_DIRS})
	endif()

	set(_fo_prev_folder "${CMAKE_FOLDER}")
	set(CMAKE_FOLDER "ThirdParty")
	AddLibrary(${target} STATIC EXCLUDE_FROM_ALL ${${STATIC_LIB_SOURCE_LIST}})
	set(CMAKE_FOLDER "${_fo_prev_folder}")
	SetTargetProperty(${target} FOLDER "ThirdParty")

	if(STATIC_LIB_LINK_LIBS)
		TargetLinkLibraries(${target} ${STATIC_LIB_LINK_LIBS})
	endif()

	if(STATIC_LIB_APPEND_TO)
		AppendList(${STATIC_LIB_APPEND_TO} ${target})
	endif()

	DisableLibWarnings(${target})
endmacro()

macro(AddCommandTarget target)
	set(options)
	set(oneValueArgs WORKING_DIRECTORY COMMENT)
	set(multiValueArgs COMMAND_ARGS DEPENDS SOURCES)
	ParseArguments(CMD_TARGET "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	set(commandTargetArgs "")

	if(CMD_TARGET_COMMAND_ARGS)
		AppendList(commandTargetArgs ${CMD_TARGET_COMMAND_ARGS})
	endif()

	if(CMD_TARGET_DEPENDS)
		AppendList(commandTargetArgs DEPENDS ${CMD_TARGET_DEPENDS})
	endif()

	if(CMD_TARGET_SOURCES)
		AppendList(commandTargetArgs SOURCES ${CMD_TARGET_SOURCES})
	endif()

	if(DEFINED CMD_TARGET_WORKING_DIRECTORY)
		AppendList(commandTargetArgs WORKING_DIRECTORY ${CMD_TARGET_WORKING_DIRECTORY})
	endif()

	if(DEFINED CMD_TARGET_COMMENT)
		AppendList(commandTargetArgs COMMENT "${CMD_TARGET_COMMENT}")
	endif()

	set(_fo_prev_folder "${CMAKE_FOLDER}")
	set(CMAKE_FOLDER "Commands")
	AddCustomTarget(${target} ${commandTargetArgs})
	set(CMAKE_FOLDER "${_fo_prev_folder}")
	SetTargetProperty(${target} FOLDER "Commands")
	AppendList(FO_COMMANDS_GROUP ${target})
endmacro()

function(SetupUnityBuild target)
	SetTargetProperties(${target}
		UNITY_BUILD ${FO_UNITY_BUILD}
		UNITY_BUILD_MODE BATCH
		UNITY_BUILD_BATCH_SIZE ${FO_UNITY_BUILD_BATCH_SIZE})

	if(FO_WINDOWS AND FO_UNITY_BUILD)
		# Public SDK headers can otherwise leak min/max macros into subsequent sources
		TargetCompileDefinitions(${target} PRIVATE NOMINMAX)
	endif()
endfunction()

# Packaging leaves out the baked library of a role the binary links, so the binary records that role beside itself.
# A binary without the record loads every role from the resources
macro(WriteNativeScriptRole target role)
	if(NOT FO_BUILD_LIBRARY)
		GetTargetProperty(outputDir ${target} RUNTIME_OUTPUT_DIRECTORY)
	else()
		GetTargetProperty(outputDir ${target} LIBRARY_OUTPUT_DIRECTORY)
	endif()

	AddCustomCommand(TARGET ${target} PRE_BUILD
		COMMAND ${CMAKE_COMMAND} -E remove -f "${outputDir}/${target}.native-scripts" VERBATIM)

	if(NOT "${role}" STREQUAL "")
		set(nativeScriptRoleFile "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.native-scripts")
		file(CONFIGURE OUTPUT "${nativeScriptRoleFile}" CONTENT "${role}\n" @ONLY)
		AddCustomCommand(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy "${nativeScriptRoleFile}" "${outputDir}/${target}.native-scripts" VERBATIM)
	endif()
endmacro()

macro(AddCoreStaticLibrary target sourceList)
	set(options)
	set(oneValueArgs APPEND_TO_GROUP)
	set(multiValueArgs LINK_LIBS)
	ParseArguments(CORE_LIB "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	StatusMessage("+ ${target}")
	if(CORE_LIB_APPEND_TO_GROUP STREQUAL "FO_CORE_LIBS_GROUP")
		set(_fo_prev_folder "${CMAKE_FOLDER}")
		set(CMAKE_FOLDER "CoreLibs")
	endif()
	AddLibrary(${target} STATIC EXCLUDE_FROM_ALL ${${sourceList}})
	SetupUnityBuild(${target})
	EnableSourceWarnings(${target})
	EnableSourceSanitizers(${target})
	if(CORE_LIB_APPEND_TO_GROUP STREQUAL "FO_CORE_LIBS_GROUP")
		set(CMAKE_FOLDER "${_fo_prev_folder}")
		SetTargetProperty(${target} FOLDER "CoreLibs")
	endif()
	AddDependencies(${target} ${FO_GEN_DEPENDENCIES})

	if(CORE_LIB_LINK_LIBS)
		TargetLinkLibraries(${target} ${CORE_LIB_LINK_LIBS})
	endif()

	if(CORE_LIB_APPEND_TO_GROUP)
		AppendList(${CORE_LIB_APPEND_TO_GROUP} ${target})
	endif()
endmacro()

function(TrackManagedRuntimeLinkInputs target)
	if(FO_MANAGED_SCRIPTING AND FO_MANAGED_RUNTIME_ARCHIVES)
		set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${FO_MANAGED_RUNTIME_ARCHIVES})
		if(FO_DOTNET_DIR AND FO_MONO_READY_MARKER)
			set(runtime_marker "${FO_DOTNET_DIR}/${FO_MONO_READY_MARKER}")
			set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${runtime_marker}")
			if(CMAKE_GENERATOR MATCHES "^Visual Studio")
				set(marker_source "${CMAKE_CURRENT_BINARY_DIR}/ManagedLinkMarkers/${target}/$<CONFIG>/marker.c")
				file(GENERATE OUTPUT "${marker_source}" CONTENT "typedef int fo_managed_runtime_link_marker;\n")
				add_custom_command(OUTPUT "${marker_source}"
					COMMAND ${CMAKE_COMMAND} -E touch "${marker_source}"
					DEPENDS "${runtime_marker}"
					VERBATIM)
				target_sources(${target} PRIVATE "${marker_source}")
			endif()
		endif()
	endif()
endfunction()

macro(SetupApplicationTarget target)
	set(options WRITE_BUILD_HASH)
	set(oneValueArgs OUTPUT_NAME TESTING_APP HEADLESS_APP NATIVE_SCRIPT_ROLE)
	set(multiValueArgs PROPERTIES LINK_LIBS DEPENDS)
	ParseArguments(APP_TARGET "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	StatusMessage("+ ${target}")
	SetupUnityBuild(${target})
	EnableSourceWarnings(${target})
	EnableSourceSanitizers(${target})
	AppendList(FO_APPLICATIONS_GROUP "${target}")
	SetTargetProperty(${target} FOLDER "Applications")

	if(FO_WEB)
		set(_fo_persistent_data_js "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/web/persistent-data.js")
		TargetLinkOptions(${target} PRIVATE "--pre-js=${_fo_persistent_data_js}")
		set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${_fo_persistent_data_js}")
	endif()

	if(APP_TARGET_DEPENDS)
		AddDependencies(${target} ${APP_TARGET_DEPENDS})
	endif()

	if(APP_TARGET_PROPERTIES)
		SetTargetProperties(${target} ${APP_TARGET_PROPERTIES})
	endif()

	if(DEFINED APP_TARGET_OUTPUT_NAME)
		SetTargetProperties(${target} OUTPUT_NAME "${APP_TARGET_OUTPUT_NAME}")
	endif()

	if(NOT APP_TARGET_TESTING_APP)
		set(APP_TARGET_TESTING_APP 0)
	endif()
	if(NOT APP_TARGET_HEADLESS_APP)
		set(APP_TARGET_HEADLESS_APP 0)
	endif()
	TargetCompileDefinitions(${target} PRIVATE
		"FO_TESTING_APP=${APP_TARGET_TESTING_APP}"
		"FO_HEADLESS_APP=${APP_TARGET_HEADLESS_APP}")

	# Every application tells the engine which native script library it links; the library joins the link list,
	# whose signature the application chose
	SetValue(appNativeScriptRole "")

	if(FO_NATIVE_SCRIPTING)
		target_sources(${target} PRIVATE "${FO_NATIVE_SCRIPT_LINKED_LIBRARY_SOURCE}")

		if(APP_TARGET_NATIVE_SCRIPT_ROLE AND "${APP_TARGET_NATIVE_SCRIPT_ROLE}" IN_LIST FO_NATIVE_SCRIPTING_STATIC_ROLES AND TARGET NativeScripts_${APP_TARGET_NATIVE_SCRIPT_ROLE})
			SetValue(appNativeScriptRole "${APP_TARGET_NATIVE_SCRIPT_ROLE}")
			AppendList(APP_TARGET_LINK_LIBS NativeScripts_${appNativeScriptRole})
			TargetCompileDefinitions(${target} PRIVATE "FO_NATIVE_SCRIPT_LINKED_ROLE=${appNativeScriptRole}")
		endif()
	endif()

	if(APP_TARGET_LINK_LIBS)
		TargetLinkLibraries(${target} ${APP_TARGET_LINK_LIBS})
	endif()

	TrackManagedRuntimeLinkInputs(${target})

	if(APP_TARGET_WRITE_BUILD_HASH)
		WriteBuildHash(${target})
	endif()

	if(FO_NATIVE_SCRIPTING AND APP_TARGET_NATIVE_SCRIPT_ROLE)
		WriteNativeScriptRole(${target} "${appNativeScriptRole}")
	endif()

	CopyManagedRuntimeToTarget(${target})
endmacro()

macro(AddExecutableApplication target sourceFile)
	set(options WIN32 WRITE_BUILD_HASH)
	set(oneValueArgs OUTPUT_DIR WORKING_DIRECTORY OUTPUT_NAME TESTING_APP HEADLESS_APP NATIVE_SCRIPT_ROLE)
	set(multiValueArgs LINK_LIBS DEPENDS EXTRA_SOURCES)
	ParseArguments(APP_EXEC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	if(APP_EXEC_WIN32)
		set(_fo_prev_folder "${CMAKE_FOLDER}")
		set(CMAKE_FOLDER "Applications")
		AddExecutable(${target} WIN32 "${sourceFile}" ${APP_EXEC_EXTRA_SOURCES})
	else()
		set(_fo_prev_folder "${CMAKE_FOLDER}")
		set(CMAKE_FOLDER "Applications")
		AddExecutable(${target} "${sourceFile}" ${APP_EXEC_EXTRA_SOURCES})
	endif()
	set(CMAKE_FOLDER "${_fo_prev_folder}")

	if(FO_WINDOWS AND CMAKE_SIZEOF_VOID_P EQUAL 4)
		TargetLinkOptions(${target} PRIVATE /LARGEADDRESSAWARE)
	endif()

	if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# ASan instrumentation inflates stack frames well past the 1 MiB Windows executable default, so
		# sanitizer configs get the same 8 MiB reserve that Linux runs already have from the default rlimit.
		# Production configs deliberately keep the 1 MiB default: this is ASan-overhead parity, not a
		# statement that the engine needs a bigger stack
		TargetLinkOptions(${target} PRIVATE $<${expr_SanitizerConfigs}:/STACK:8388608>)
	endif()

	set(appExecArgs
		PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY ${APP_EXEC_OUTPUT_DIR}
		VS_DEBUGGER_WORKING_DIRECTORY ${APP_EXEC_WORKING_DIRECTORY}
		OUTPUT_NAME ${APP_EXEC_OUTPUT_NAME}
		TESTING_APP ${APP_EXEC_TESTING_APP}
		HEADLESS_APP ${APP_EXEC_HEADLESS_APP}
		NATIVE_SCRIPT_ROLE ${APP_EXEC_NATIVE_SCRIPT_ROLE}
		LINK_LIBS ${APP_EXEC_LINK_LIBS}
		DEPENDS ${APP_EXEC_DEPENDS})

	if(APP_EXEC_WRITE_BUILD_HASH)
		AppendList(appExecArgs WRITE_BUILD_HASH)
	endif()

	SetupApplicationTarget(${target} ${appExecArgs})
endmacro()

macro(AddSharedApplication target sourceFile)
	set(options WRITE_BUILD_HASH NO_PREFIX)
	set(oneValueArgs OUTPUT_DIR OUTPUT_NAME TESTING_APP HEADLESS_APP NATIVE_SCRIPT_ROLE)
	set(multiValueArgs LINK_LIBS DEPENDS EXTRA_PROPERTIES)
	ParseArguments(APP_SHARED "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

	set(_fo_prev_folder "${CMAKE_FOLDER}")
	set(CMAKE_FOLDER "Applications")
	AddLibrary(${target} SHARED "${sourceFile}")
	set(CMAKE_FOLDER "${_fo_prev_folder}")

	set(appSharedProperties
		LIBRARY_OUTPUT_DIRECTORY ${APP_SHARED_OUTPUT_DIR})

	if(APP_SHARED_EXTRA_PROPERTIES)
		AppendList(appSharedProperties ${APP_SHARED_EXTRA_PROPERTIES})
	endif()

	set(appSharedArgs
		PROPERTIES ${appSharedProperties}
		OUTPUT_NAME ${APP_SHARED_OUTPUT_NAME}
		TESTING_APP ${APP_SHARED_TESTING_APP}
		HEADLESS_APP ${APP_SHARED_HEADLESS_APP}
		NATIVE_SCRIPT_ROLE ${APP_SHARED_NATIVE_SCRIPT_ROLE}
		LINK_LIBS ${APP_SHARED_LINK_LIBS}
		DEPENDS ${APP_SHARED_DEPENDS})

	if(APP_SHARED_WRITE_BUILD_HASH)
		AppendList(appSharedArgs WRITE_BUILD_HASH)
	endif()

	SetupApplicationTarget(${target} ${appSharedArgs})

	if(FO_LINUX)
		# Runtime modules are dlopen'ed by an engine host executable that exports its own engine
		# symbols (-rdynamic). Bind the module's global references to its own
		# definitions so it keeps private global data and allocator state instead of interposing
		# on the host's copies; the host/runtime C ABI never transfers ownership across modules
		TargetLinkOptions(${target} PRIVATE -Wl,-Bsymbolic)

		# A symbol the module lacks would silently bind to the host's copy, or fail in a host without one. A sanitizer
		# module leaves the runtime undefined on purpose: it comes from the host
		TargetLinkOptions(${target} PRIVATE $<$<NOT:${expr_SanitizerConfigs}>:-Wl,-z,defs>)
	endif()

	if(APP_SHARED_NO_PREFIX)
		set_target_properties(${target} PROPERTIES PREFIX "")
	endif()
endmacro()

# Copy a runtime file (DLL, .so, .dylib, ...) next to the target's output
# binary as a POST_BUILD step. Silently does nothing if runtimePath is empty,
# the file does not exist, or the target has not been declared — so callers
# can wire it up unconditionally for optional dependencies (Steamworks SDK,
# managed runtime, plugin DLLs, ...).
function(CopyRuntimeToTarget targetName runtimePath)
	if(NOT runtimePath OR NOT EXISTS "${runtimePath}" OR NOT TARGET ${targetName})
		return()
	endif()

	GetFilenameComponent(runtimeFileName "${runtimePath}" NAME)
	AddCustomCommand(TARGET ${targetName} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "${runtimePath}" "$<TARGET_FILE_DIR:${targetName}>"
		COMMENT "Copy ${runtimeFileName} runtime for ${targetName}")
endfunction()

function(CopyManagedRuntimeToTarget targetName)
	if(NOT FO_MANAGED_SCRIPTING OR NOT TARGET ${targetName})
		return()
	endif()
	if(NOT TARGET PrepareManagedRuntimePayload OR NOT DEFINED FO_MANAGED_RUNTIME_PAYLOAD_DIR)
		return()
	endif()

	add_dependencies(${targetName} PrepareManagedRuntimePayload)
	AddCustomCommand(TARGET ${targetName} POST_BUILD
		COMMAND ${CMAKE_COMMAND}
			-DINPUT_DIR="${FO_MANAGED_RUNTIME_PAYLOAD_DIR}"
			-DOUTPUT_DIR="$<TARGET_FILE_DIR:${targetName}>"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/CopyManagedRuntime.cmake"
		COMMENT "Copy Managed runtime for ${targetName}")
endfunction()

# Wire one CMake target's output binary to be copied next to another's output
# binary as a POST_BUILD step, and ensure the producer is built first. Useful
# for shared libraries / plugins that must sit next to a host executable
# (e.g. AngelScript debugger plugin next to a tool host, ...). Silently does
# nothing if either target is missing; requesting the same pair twice aborts configure
function(CopyTargetRuntimeToTarget consumerTarget producerTarget)
	if(NOT TARGET ${consumerTarget} OR NOT TARGET ${producerTarget})
		return()
	endif()

	# A repeated pair means two owners maintain one runtime list, and only one may remain
	GetTargetProperty(copiedRuntimes ${consumerTarget} FO_COPIED_RUNTIME_TARGETS)

	if("${producerTarget}" IN_LIST copiedRuntimes)
		if("${producerTarget}" STREQUAL "${FO_DEV_NAME}_BakerLib")
			AbortMessage("CopyTargetRuntimeToTarget: the Applications stage already copies ${producerTarget} next to ${consumerTarget}; remove the project-side copy")
		endif()

		AbortMessage("CopyTargetRuntimeToTarget: ${producerTarget} is already copied next to ${consumerTarget}; remove the duplicate call")
	endif()

	set_property(TARGET ${consumerTarget} APPEND PROPERTY FO_COPIED_RUNTIME_TARGETS ${producerTarget})
	add_dependencies(${consumerTarget} ${producerTarget})
	AddCustomCommand(TARGET ${consumerTarget} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${producerTarget}>" "$<TARGET_FILE_DIR:${consumerTarget}>"
		COMMENT "Copy ${producerTarget} runtime for ${consumerTarget}")
endfunction()
