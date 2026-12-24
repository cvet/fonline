cmake_minimum_required(VERSION 3.22)

# Build applications and extend through AddStageHook(Applications Pre|Post <macro-name>)

# Applications
StatusMessage("Applications:")

# Every application compiles the lookup of the native script library its own build links (see SetupApplicationTarget)
SetValue(FO_NATIVE_SCRIPT_LINKED_LIBRARY_SOURCE "${FO_ENGINE_ROOT}/Source/Applications/NativeScriptLinkedLibrary.cpp")

if(NOT CMAKE_CROSSCOMPILING AND (FO_WINDOWS OR FO_LINUX OR FO_MAC))
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/resource-pack-hash"
        "${CMAKE_CURRENT_BINARY_DIR}/ResourcePackHash")
endif()

if(FO_BUILD_CLIENT)
    if(NOT FO_BUILD_LIBRARY)
        AddExecutableApplication(${FO_DEV_NAME}_Client "${FO_ENGINE_ROOT}/Source/Applications/ClientApp.cpp"
            WIN32
            OUTPUT_DIR ${FO_CLIENT_OUTPUT}
            WORKING_DIRECTORY ${FO_OUTPUT_PATH}
            OUTPUT_NAME ${FO_DEV_NAME}_Client
            TESTING_APP 0
            NATIVE_SCRIPT_ROLE Client
            LINK_LIBS AppFrontend ClientLib
            EXTRA_SOURCES ${FO_RC_FILE}
            WRITE_BUILD_HASH)

        if(FO_WINDOWS OR FO_LINUX OR FO_MAC)
            AddSharedApplication(${FO_DEV_NAME}_ClientLib "${FO_ENGINE_ROOT}/Source/Applications/ClientLib.cpp"
                OUTPUT_DIR ${FO_CLIENT_OUTPUT}
                OUTPUT_NAME ${FO_DEV_NAME}_ClientLib
                TESTING_APP 0
                NATIVE_SCRIPT_ROLE Client
                LINK_LIBS PRIVATE AppFrontend ClientLib
                EXTRA_PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${FO_CLIENT_OUTPUT}
                NO_PREFIX
                WRITE_BUILD_HASH)

            add_custom_command(TARGET ${FO_DEV_NAME}_ClientLib POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:${FO_DEV_NAME}_ClientLib>"
                    "${FO_CLIENT_OUTPUT}/${FO_DEV_NAME}_Client${CMAKE_SHARED_LIBRARY_SUFFIX}"
                COMMENT "Copy client runtime library to host-derived module name")

            # A native client launch loads the sibling runtime module by default. Keep the
            # runnable host target from leaving a stale module next to a fresh executable
            add_dependencies(${FO_DEV_NAME}_Client ${FO_DEV_NAME}_ClientLib)

            AddExecutableApplication(${FO_DEV_NAME}_ClientHeadless "${FO_ENGINE_ROOT}/Source/Applications/ClientApp.cpp"
                OUTPUT_DIR ${FO_CLIENT_OUTPUT}
                WORKING_DIRECTORY ${FO_OUTPUT_PATH}
                OUTPUT_NAME ${FO_DEV_NAME}_ClientHeadless
                TESTING_APP 0
                NATIVE_SCRIPT_ROLE Client
                HEADLESS_APP 1
                LINK_LIBS AppHeadless ClientLib
                WRITE_BUILD_HASH)

            AddSharedApplication(${FO_DEV_NAME}_ClientLibHeadless "${FO_ENGINE_ROOT}/Source/Applications/ClientLib.cpp"
                OUTPUT_DIR ${FO_CLIENT_OUTPUT}
                OUTPUT_NAME ${FO_DEV_NAME}_ClientLibHeadless
                TESTING_APP 0
                NATIVE_SCRIPT_ROLE Client
                HEADLESS_APP 1
                LINK_LIBS PRIVATE AppHeadless ClientLib
                EXTRA_PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${FO_CLIENT_OUTPUT}
                NO_PREFIX
                WRITE_BUILD_HASH)

            add_custom_command(TARGET ${FO_DEV_NAME}_ClientLibHeadless POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:${FO_DEV_NAME}_ClientLibHeadless>"
                    "${FO_CLIENT_OUTPUT}/${FO_DEV_NAME}_ClientHeadless${CMAKE_SHARED_LIBRARY_SUFFIX}"
                COMMENT "Copy headless client runtime library to host-derived module name")

            add_dependencies(${FO_DEV_NAME}_ClientHeadless ${FO_DEV_NAME}_ClientLibHeadless)
        endif()
    else()
        AddSharedApplication(${FO_DEV_NAME}_Client "${FO_ENGINE_ROOT}/Source/Applications/ClientApp.cpp"
            OUTPUT_DIR ${FO_CLIENT_OUTPUT}
            OUTPUT_NAME ${FO_DEV_NAME}_Client
            TESTING_APP 0
            NATIVE_SCRIPT_ROLE Client
            LINK_LIBS AppFrontend ClientLib
            WRITE_BUILD_HASH)
    endif()
endif()

if(FO_BUILD_SERVER)
    AddExecutableApplication(
        ${FO_DEV_NAME}_Server
        "${FO_ENGINE_ROOT}/Source/Applications/ServerApp.cpp"
        WIN32
        OUTPUT_DIR ${FO_SERVER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_Server
        TESTING_APP 0
        NATIVE_SCRIPT_ROLE Server
        LINK_LIBS ServerLib ClientLib AppFrontend
        EXTRA_SOURCES ${FO_RC_FILE}
        WRITE_BUILD_HASH)

    if(FO_WINDOWS)
        AddExecutableApplication(
            ${FO_DEV_NAME}_ServerService
            "${FO_ENGINE_ROOT}/Source/Applications/ServerServiceApp.cpp"
            OUTPUT_DIR ${FO_SERVER_OUTPUT}
            WORKING_DIRECTORY ${FO_OUTPUT_PATH}
            OUTPUT_NAME ${FO_DEV_NAME}_ServerService
            TESTING_APP 0
            NATIVE_SCRIPT_ROLE Server
            LINK_LIBS ServerLib ClientLib AppHeadless
            WRITE_BUILD_HASH)
    else()
        AddExecutableApplication(
            ${FO_DEV_NAME}_ServerDaemon
            "${FO_ENGINE_ROOT}/Source/Applications/ServerDaemonApp.cpp"
            OUTPUT_DIR ${FO_SERVER_OUTPUT}
            WORKING_DIRECTORY ${FO_OUTPUT_PATH}
            OUTPUT_NAME ${FO_DEV_NAME}_ServerDaemon
            TESTING_APP 0
            NATIVE_SCRIPT_ROLE Server
            LINK_LIBS ServerLib ClientLib AppHeadless
            WRITE_BUILD_HASH)
    endif()
endif()

# Coverage integration processes reuse the instrumented libraries from the unit-test build
if(FO_BUILD_SERVER OR FO_CODE_COVERAGE)
    AddExecutableApplication(
        ${FO_DEV_NAME}_ServerHeadless
        "${FO_ENGINE_ROOT}/Source/Applications/ServerHeadlessApp.cpp"
        OUTPUT_DIR ${FO_SERVER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_ServerHeadless
        TESTING_APP 0
        NATIVE_SCRIPT_ROLE Server
        LINK_LIBS ServerLib ClientLib AppHeadless
        WRITE_BUILD_HASH)
endif()

if(FO_BUILD_MAPPER)
    AddExecutableApplication(${FO_DEV_NAME}_Mapper "${FO_ENGINE_ROOT}/Source/Applications/MapperApp.cpp"
        WIN32
        OUTPUT_DIR ${FO_MAPPER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_Mapper
        TESTING_APP 0
        NATIVE_SCRIPT_ROLE Mapper
        LINK_LIBS AppFrontend MapperLib ClientLib BakerLib
        EXTRA_SOURCES ${FO_RC_FILE}
        WRITE_BUILD_HASH)

    AddExecutableApplication(${FO_DEV_NAME}_AnimationViewer "${FO_ENGINE_ROOT}/Source/Applications/AnimationViewerApp.cpp"
        WIN32
        OUTPUT_DIR ${FO_ANIMATION_VIEWER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_AnimationViewer
        TESTING_APP 0
        LINK_LIBS AppFrontend AnimationViewerLib ClientLib BakerLib
        EXTRA_SOURCES ${FO_RC_FILE}
        WRITE_BUILD_HASH)

    AddExecutableApplication(${FO_DEV_NAME}_ParticleViewer "${FO_ENGINE_ROOT}/Source/Applications/ParticleViewerApp.cpp"
        WIN32
        OUTPUT_DIR ${FO_PARTICLE_VIEWER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_ParticleViewer
        TESTING_APP 0
        LINK_LIBS AppFrontend ParticleViewerLib ClientLib BakerLib
        EXTRA_SOURCES ${FO_RC_FILE}
        WRITE_BUILD_HASH)

    AddExecutableApplication(${FO_DEV_NAME}_GeometryViewer "${FO_ENGINE_ROOT}/Source/Applications/GeometryViewerApp.cpp"
        WIN32
        OUTPUT_DIR ${FO_GEOMETRY_VIEWER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_GeometryViewer
        TESTING_APP 0
        LINK_LIBS AppFrontend GeometryViewerLib ClientLib BakerLib
        EXTRA_SOURCES ${FO_RC_FILE}
        WRITE_BUILD_HASH)
endif()

if(FO_BUILD_ASCOMPILER)
    AddExecutableApplication(
        ${FO_DEV_NAME}_ASCompiler
        "${FO_ENGINE_ROOT}/Source/Applications/ASCompilerApp.cpp"
        OUTPUT_DIR ${FO_ASCOMPILER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_ASCompiler
        TESTING_APP 0
        LINK_LIBS AppHeadless BakerLib
        DEPENDS ${FO_GEN_DEPENDENCIES}
        WRITE_BUILD_HASH)
endif()

if(FO_MANAGED_SCRIPTING AND FO_BUILD_BAKER_LIB)
    AddExecutableApplication(
        ${FO_DEV_NAME}_ManagedScriptBaker
        "${FO_ENGINE_ROOT}/Source/Applications/ManagedScriptBakerApp.cpp"
        OUTPUT_DIR ${FO_BAKER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_ManagedScriptBaker
        TESTING_APP 0
        LINK_LIBS AppHeadless BakerLib
        DEPENDS ${FO_GEN_DEPENDENCIES}
        WRITE_BUILD_HASH)
endif()

if(FO_BUILD_BAKER OR FO_CODE_COVERAGE)
    AddExecutableApplication(${FO_DEV_NAME}_Baker "${FO_ENGINE_ROOT}/Source/Applications/BakerApp.cpp"
        OUTPUT_DIR ${FO_BAKER_OUTPUT}
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        OUTPUT_NAME ${FO_DEV_NAME}_Baker
        TESTING_APP 0
        LINK_LIBS AppHeadless BakerLib
        WRITE_BUILD_HASH)

    if(TARGET FOnlineResourcePackHash)
        add_dependencies(${FO_DEV_NAME}_Baker FOnlineResourcePackHash)
    endif()

    if(FO_BUILD_BAKER AND NOT FO_WEB)
        AddSharedApplication(${FO_DEV_NAME}_BakerLib "${FO_ENGINE_ROOT}/Source/Applications/BakerLib.cpp"
            OUTPUT_DIR ${FO_BAKER_OUTPUT}
            OUTPUT_NAME ${FO_DEV_NAME}_BakerLib
            TESTING_APP 0
            LINK_LIBS PRIVATE BakerLib ClientLib AppHeadless
            EXTRA_PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY ${FO_BAKER_OUTPUT}
                CXX_VISIBILITY_PRESET hidden
                VISIBILITY_INLINES_HIDDEN YES
            NO_PREFIX
            WRITE_BUILD_HASH)

        if(FO_LINUX)
            # The baker is loaded into hosts built with different allocator/sanitizer settings. Keep
            # every implementation symbol local so the plugin cannot interpose its allocator or
            # engine globals on the host; FO_BakeResources is the complete C ABI boundary
            SetValue(bakerLibExports "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/exports/BakerLib.map")
            SetValue(verifyDynamicExports "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/VerifyDynamicExports.cmake")
            TargetLinkOptions(${FO_DEV_NAME}_BakerLib PRIVATE
                -Wl,--exclude-libs,ALL
                "-Wl,--version-script,${bakerLibExports}")
            AddCustomCommand(TARGET ${FO_DEV_NAME}_BakerLib POST_BUILD
                COMMAND ${CMAKE_COMMAND}
                    "-DNM_EXECUTABLE=${CMAKE_NM}"
                    "-DLIBRARY_PATH=$<TARGET_FILE:${FO_DEV_NAME}_BakerLib>"
                    "-DEXPECTED_EXPORTS=FO_BakeResources"
                    -P "${verifyDynamicExports}"
                COMMENT "Verify ${FO_DEV_NAME}_BakerLib public exports"
                VERBATIM)
        endif()
    endif()
endif()

# Unpackaged entry points started with AppInitFlags::PrebakeResources load the baker library from
# their executable directory; a library client runs inside a foreign host, so it gets no copy
if(TARGET ${FO_DEV_NAME}_BakerLib)
    SetValue(prebakeApplications Server ServerService ServerDaemon ServerHeadless)

    if(NOT FO_BUILD_LIBRARY)
        AppendList(prebakeApplications Client ClientHeadless)
    endif()

    foreach(prebakeApplication IN LISTS prebakeApplications)
        CopyTargetRuntimeToTarget(${FO_DEV_NAME}_${prebakeApplication} ${FO_DEV_NAME}_BakerLib)
    endforeach()
endif()

if(FO_FUZZING)
    SetValue(fuzzingTarget ${FO_DEV_NAME}_Fuzzing)

    AddExecutableApplication(
        ${fuzzingTarget}
        "${FO_ENGINE_ROOT}/Source/Applications/FuzzingApp.cpp"
        OUTPUT_DIR ${FO_TESTS_OUTPUT}
        WORKING_DIRECTORY ${FO_TESTS_OUTPUT}
        OUTPUT_NAME ${fuzzingTarget}
        TESTING_APP 1
        LINK_LIBS CommonLib
        DEPENDS ${FO_GEN_DEPENDENCIES})

    # The library brings its own main
    TargetLinkOptions(${fuzzingTarget} PRIVATE -fsanitize=fuzzer)

    AddCommandTarget(RunFuzzing
        COMMAND_ARGS COMMAND
            ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/run_fuzzing.py"
            --binary "$<TARGET_FILE:${fuzzingTarget}>"
            --work-dir "${CMAKE_CURRENT_BINARY_DIR}/Fuzzing"
        DEPENDS ${fuzzingTarget}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Run fuzzing")
endif()

if(FO_UNIT_TESTS OR FO_CODE_COVERAGE)
    SetValue(FO_CODE_COVERAGE_BACKEND "")

    if(FO_CODE_COVERAGE)
        if(MSVC)
            SetValue(FO_CODE_COVERAGE_BACKEND "msvc")
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            SetValue(FO_CODE_COVERAGE_BACKEND "llvm")
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
            SetValue(FO_CODE_COVERAGE_BACKEND "gcc")
        else()
            AbortMessage("Code coverage backend is not configured for the selected compiler")
        endif()
    endif()

    # Test hosts combine entry points and test helpers with incompatible global aliases
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Applications/MapperApp.cpp" SKIP_UNITY_BUILD_INCLUSION ON)
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Applications/ServerServiceApp.cpp" SKIP_UNITY_BUILD_INCLUSION ON)
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Applications/ServerDaemonApp.cpp" SKIP_UNITY_BUILD_INCLUSION ON)
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Applications/ServerHeadlessApp.cpp" SKIP_UNITY_BUILD_INCLUSION ON)
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Applications/ClientApp.cpp" SKIP_UNITY_BUILD_INCLUSION ON)
    AppendSourceProperty("${FO_ENGINE_ROOT}/Source/Tests/Test_ServerEngine.cpp" SKIP_UNITY_BUILD_INCLUSION ON)

    macro(SetupTestBuild name)
        SetValue(target ${FO_DEV_NAME}_${name})
        SetValue(testBuildSources
            ${FO_TESTS_SOURCE}
            "${FO_ENGINE_ROOT}/Source/Applications/MapperApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/BakerApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/ServerApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/ServerServiceApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/ServerDaemonApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/ServerHeadlessApp.cpp"
            "${FO_ENGINE_ROOT}/Source/Applications/ClientApp.cpp")

        AddExecutableApplication(
            ${target}
            "${FO_ENGINE_ROOT}/Source/Applications/TestingApp.cpp"
            OUTPUT_DIR ${FO_TESTS_OUTPUT}
            WORKING_DIRECTORY ${FO_TESTS_OUTPUT}
            OUTPUT_NAME ${target}
            TESTING_APP 1
            LINK_LIBS BakerLib MapperLib ${FO_TESTING_LIBS} ClientLib ServerLib AppHeadless
            DEPENDS ${FO_GEN_DEPENDENCIES}
            EXTRA_SOURCES ${testBuildSources})

        TargetCompileDefinitions(${target} PRIVATE RPMALLOC_ENABLE_TESTS=1)

        if("${name}" STREQUAL "CodeCoverage")
            SetValue(coverageTool
                ${Python3_EXECUTABLE}
                "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/codecoverage.py")
            SetValue(coverageToolArgs
                --workspace-root "${CMAKE_CURRENT_SOURCE_DIR}"
                --build-dir "${CMAKE_CURRENT_BINARY_DIR}"
                --binary "$<TARGET_FILE:${target}>"
                --backend "${FO_CODE_COVERAGE_BACKEND}"
                --output-dir "${FO_COVERAGE_OUTPUT}")

            AddCommandTarget(CleanCodeCoverageData
                COMMAND_ARGS COMMAND ${coverageTool} clean ${coverageToolArgs}
                DEPENDS ${target}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Clean code coverage data")

            AddCommandTarget(Run${name}
                COMMAND_ARGS COMMAND ${coverageTool} run ${coverageToolArgs}
                DEPENDS ${target}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Run ${name}")

            AddCommandTarget(GenerateCodeCoverageReport
                COMMAND_ARGS COMMAND ${coverageTool} report ${coverageToolArgs}
                DEPENDS Run${name}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Generate code coverage report")

            AddCommandTarget(AnalyzeCodeCoverage
                COMMAND_ARGS COMMAND ${coverageTool} full ${coverageToolArgs}
                DEPENDS ${target}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Run code coverage and generate report")
        else()
            AddCommandTarget(Run${name}
                COMMAND_ARGS COMMAND
                    ${CMAKE_COMMAND}
                    "-DTEST_EXECUTABLE=$<TARGET_FILE:${target}>"
                    "-DTEST_WORKING_DIRECTORY=${CMAKE_CURRENT_SOURCE_DIR}"
                    "-DTEST_LOG=${CMAKE_CURRENT_BINARY_DIR}/Testing/${target}-$<CONFIG>.log"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/RunTestExecutable.cmake"
                DEPENDS ${target}
                COMMENT "Run ${name}")
        endif()
    endmacro()

    if(FO_UNIT_TESTS)
        SetupTestBuild(UnitTests)
        include("${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/ResourceUsageIntegration.cmake")
        SetupResourceUsageIntegrationTests()
    endif()

    if(FO_CODE_COVERAGE)
        SetupTestBuild(CodeCoverage)

        if(NOT FO_WEB AND NOT FO_MAC AND NOT FO_IOS AND NOT FO_ANDROID AND
            (FO_CODE_COVERAGE_BACKEND STREQUAL "llvm" OR FO_CODE_COVERAGE_BACKEND STREQUAL "gcc"))
            foreach(coverageApp IN ITEMS ${FO_DEV_NAME}_ServerHeadless ${FO_DEV_NAME}_Baker ${FO_DEV_NAME}_ManagedScriptBaker)
                if(TARGET ${coverageApp})
                    target_sources(${coverageApp} PRIVATE
                        "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/cmake/helpers/CoverageQuickExit.c")
                    TargetCompileDefinitions(${coverageApp} PRIVATE
                        "FO_CODE_COVERAGE_LLVM=$<STREQUAL:${FO_CODE_COVERAGE_BACKEND},llvm>"
                        "FO_CODE_COVERAGE_GCC=$<STREQUAL:${FO_CODE_COVERAGE_BACKEND},gcc>")
                endif()
            endforeach()
        endif()
    endif()
endif()
