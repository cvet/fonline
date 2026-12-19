cmake_minimum_required(VERSION 3.22)
project(FOnlineStarter)

include(Engine/BuildTools/Init.cmake)

SetOption(FO_MAIN_CONFIG "FOnlineStarter.fomain")
SetOption(FO_DEV_NAME "FOSTART")
SetOption(FO_NICE_NAME "FOnline Starter")
SetOption(FO_ENABLE_3D ON)
SetOption(FO_ANGELSCRIPT_SCRIPTING ON)
SetOption(FO_NATIVE_SCRIPTING OFF)
SetOption(FO_MANAGED_SCRIPTING OFF)
SetOption(FO_GEOMETRY HEXAGONAL)
SetOption(FO_MAP_HEX_WIDTH 32)
SetOption(FO_MAP_HEX_HEIGHT 16)
SetOption(FO_MAP_CAMERA_ANGLE 25.6589)

SetOption(FO_UNIT_TESTS ON)
SetOption(FO_OUTPUT_PATH ${CMAKE_BINARY_DIR})

StartProjectGeneration()
RegisterProjectOptions()
AddThirdPartyLibraries()
add_library(StarterProjectDependency INTERFACE)
target_compile_definitions(StarterProjectDependency INTERFACE FO_STARTER_PROJECT_DEPENDENCY=1)
# Current revision-pinned project-library integration point.
list(APPEND FO_SERVER_LIBS StarterProjectDependency)
AddEngineSources(
    SERVER StarterServerExtension.cpp)
RegisterEngineSources()
SetupCodeGeneration()
BuildCoreLibraries()
BuildApplications()
SetupScriptsAndBaking()
BuildPackages()

if(FO_BUILD_SERVER AND FO_BUILD_BAKER)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    # Throwaway local secure-channel identity in the ignored Workspace/: the config reads the secret at run time
    # and every server needs it, so every bake creates the pair first and keeps an existing secret
    add_custom_target(ProvisionStarterChannelKey
        COMMAND ${Python3_EXECUTABLE}
            "${FO_BUILDTOOLS_DIR}/secure_channel_key.py"
            ensure-pair
            Workspace/StarterChannel.key
            Workspace/StarterChannel.pub
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        VERBATIM
        COMMENT "Provision the local starter channel key")

    add_dependencies(BakeResources ProvisionStarterChannelKey)
    add_dependencies(ForceBakeResources ProvisionStarterChannelKey)

    add_custom_target(RunStarterSmoke
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/run_starter_smoke.py"
            $<TARGET_FILE:FOSTART_ServerHeadless>
            "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MAIN_CONFIG}"
            "${FO_OUTPUT_PATH}/Baking/Metadata/Metadata.fometa-server"
            "${FO_OUTPUT_PATH}/Baking/Metadata/Metadata.fometa-client"
        DEPENDS FOSTART_ServerHeadless BakeResources
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        VERBATIM
        USES_TERMINAL
        COMMENT "Run minimal FOnline starter smoke")
endif()

FinalizeProjectGeneration()
