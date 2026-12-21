cmake_minimum_required(VERSION 3.22)

# Build core libraries and extend through AddStageHook(CoreLibs Pre|Post <macro-name>)

# Core libs
StatusMessage("Core libs:")

AddCoreStaticLibrary(EssentialsLib FO_ESSENTIALS_SOURCE
    APPEND_TO_GROUP FO_CORE_LIBS_GROUP
    LINK_LIBS ${FO_ESSENTIALS_SYSTEM_LIBS} ${FO_ESSENTIALS_LIBS})

if(FO_BUILD_COMMON_LIB)
    SetValue(FO_APP_HEADLESS_SOURCE
        "${FO_ENGINE_ROOT}/Source/Frontend/Application.h"
        "${FO_ENGINE_ROOT}/Source/Frontend/ApplicationInit.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/ApplicationHeadless.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/ApplicationStub.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-Null.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/Rendering.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/Rendering.h"
        "${FO_ENGINE_ROOT}/Source/Frontend/VulkanColorFormat.cpp"
        "${FO_ENGINE_ROOT}/Source/Frontend/VulkanColorFormat.h")
    AddCoreStaticLibrary(AppHeadless FO_APP_HEADLESS_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP)
    TargetCompileDefinitions(AppHeadless PRIVATE "FO_HEADLESS_APP=1")
    TargetIncludeDirectories(AppHeadless SYSTEM PUBLIC $<$<BOOL:${FO_HAVE_VULKAN}>:${CMAKE_SOURCE_DIR}/${FO_SDL_DIR}/src/video/khronos>)

    if(NOT FO_HEADLESS_ONLY)
        SetValue(FO_APP_FRONTEND_SOURCE
            "${FO_ENGINE_ROOT}/Source/Frontend/Application.h"
            "${FO_ENGINE_ROOT}/Source/Frontend/ApplicationInit.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Application.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/ApplicationStub.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-Null.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering.h"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-Direct3D.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-OpenGL.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-Vulkan.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/Rendering-SDLGpu.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/VulkanColorFormat.cpp"
            "${FO_ENGINE_ROOT}/Source/Frontend/VulkanColorFormat.h")
        AddCoreStaticLibrary(AppFrontend FO_APP_FRONTEND_SOURCE
            APPEND_TO_GROUP FO_CORE_LIBS_GROUP
            LINK_LIBS ${FO_RENDER_SYSTEM_LIBS} ${FO_RENDER_LIBS})
        TargetCompileDefinitions(AppFrontend PRIVATE "FO_HEADLESS_APP=0")
        # Vulkan needs only SDL's vendored headers because the loader resolves dynamically.
        # Anchor FO_SDL_DIR because target_include_directories requires an absolute path
        TargetIncludeDirectories(AppFrontend SYSTEM PUBLIC $<$<BOOL:${FO_HAVE_VULKAN}>:${CMAKE_SOURCE_DIR}/${FO_SDL_DIR}/src/video/khronos>)
    endif()

    AddCoreStaticLibrary(CommonLib FO_COMMON_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS EssentialsLib ${FO_COMMON_SYSTEM_LIBS} ${FO_COMMON_LIBS})

    # Backend headers self-guard on their feature macro, so the startup glue can include them
    # unconditionally — but only if the directory is on the include path in every configuration
    TargetIncludeDirectories(CommonLib PUBLIC
        "${FO_ENGINE_ROOT}/Source/Scripting/AngelScript"
        "${FO_ENGINE_ROOT}/Source/Scripting/Native")

    if(FO_HAVE_AGENT_INTERFACE)
        AddCoreStaticLibrary(AgentLib FO_AGENT_SOURCE
            APPEND_TO_GROUP FO_CORE_LIBS_GROUP
            LINK_LIBS CommonLib)

        # Only the agent host carries the marker, so a change of roles rebuilds one source file
        TargetCompileDefinitions(AgentLib PRIVATE "FO_AGENT_BUILD_ROLES=\"${FO_AGENT_BUILD_ROLES}\"")
    endif()
endif()

if(FO_ANGELSCRIPT_SCRIPTING)
    SetValue(FO_ANGELSCRIPT_SCRIPTING_DIR
        "${FO_ENGINE_ROOT}/Source/Scripting/AngelScript")
    SetValue(FO_ANGELSCRIPT_SCRIPTING_SOURCE
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptArray.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptArray.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptAttributes.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptAttributes.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptBackend.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptBackend.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptCall.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptCall.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptContext.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptContext.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDict.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDict.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDocumentMigrations.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDocumentMigrations.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDebugger.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptDebugger.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptEntity.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptEntity.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptGlobals.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptGlobals.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptHelpers.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptHelpers.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptMath.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptMath.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptReflection.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptReflection.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptRemoteCalls.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptRemoteCalls.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptScripting.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptScripting.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptString.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptString.h"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptTypes.cpp"
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}/AngelScriptTypes.h")
    AddCoreStaticLibrary(AngelScriptScripting FO_ANGELSCRIPT_SCRIPTING_SOURCE
         APPEND_TO_GROUP FO_CORE_LIBS_GROUP
         LINK_LIBS CommonLib AngelScriptCore AngelScriptPreprocessor)
    TargetIncludeDirectories(AngelScriptScripting PUBLIC
        "${FO_ANGELSCRIPT_SCRIPTING_DIR}")
endif()

if(FO_NATIVE_SCRIPTING)
    SetValue(FO_NATIVE_SCRIPTING_DIR
        "${FO_ENGINE_ROOT}/Source/Scripting/Native")
    SetValue(FO_NATIVE_SCRIPTING_SOURCE
        "${FO_NATIVE_SCRIPTING_DIR}/Sdk/NativeScriptAbi.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptManifest.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptManifest.cpp"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptValues.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptValues.cpp"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptPropertyCodec.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptPropertyCodec.cpp"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptHost.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptHost.cpp"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptBackend.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScriptBackend.cpp"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScripting.h"
        "${FO_NATIVE_SCRIPTING_DIR}/NativeScripting.cpp")
    AddCoreStaticLibrary(NativeScripting FO_NATIVE_SCRIPTING_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS CommonLib)
    TargetIncludeDirectories(NativeScripting PUBLIC
        "${FO_NATIVE_SCRIPTING_DIR}"
        "${FO_NATIVE_SCRIPTING_DIR}/Sdk")
endif()

if(FO_BUILD_CLIENT_LIB)
    AddCoreStaticLibrary(ClientLib FO_CLIENT_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS CommonLib ${FO_CLIENT_SYSTEM_LIBS} ${FO_CLIENT_LIBS} $<$<BOOL:${FO_ANGELSCRIPT_SCRIPTING}>:AngelScriptScripting> $<$<BOOL:${FO_NATIVE_SCRIPTING}>:NativeScripting> $<$<BOOL:${FO_HAVE_AGENT_CLIENT}>:AgentLib>)
endif()

# Static role libraries join the applications of their role (see SetupApplicationTarget), never a core library that
# several applications share. The engine compile options apply to the generated project as well, which a library
# loaded at runtime builds without
if(FO_NATIVE_SCRIPTS_STATIC_PROJECT)
    SetValue(FO_NATIVE_SCRIPT_STATIC ON)
    get_filename_component(FO_NATIVE_SCRIPT_SDK_DIR "${FO_NATIVE_SCRIPTING_DIR}/Sdk" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    # The modules come from the checkout this build configures, so a project exported from a bake on another host
    # links like one left beside its sources
    SetValue(FO_NATIVE_SCRIPT_SOURCE_DIR "${CMAKE_SOURCE_DIR}")
    add_subdirectory("${FO_NATIVE_SCRIPTS_STATIC_PROJECT}" "${CMAKE_CURRENT_BINARY_DIR}/NativeScripts" EXCLUDE_FROM_ALL)
endif()

if(FO_BUILD_SERVER_LIB)
    AddCoreStaticLibrary(ServerLib FO_SERVER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS CommonLib ${FO_SERVER_SYSTEM_LIBS} ${FO_SERVER_LIBS} $<$<BOOL:${FO_ANGELSCRIPT_SCRIPTING}>:AngelScriptScripting> $<$<BOOL:${FO_NATIVE_SCRIPTING}>:NativeScripting> $<$<BOOL:${FO_HAVE_AGENT_SERVER}>:AgentLib>)
endif()

if(FO_BUILD_MAPPER_LIB)
    AddCoreStaticLibrary(AnimationViewerLib FO_ANIMATION_VIEWER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS ClientLib CommonLib)

    AddCoreStaticLibrary(ParticleViewerLib FO_PARTICLE_VIEWER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS ClientLib CommonLib)

    AddCoreStaticLibrary(GeometryViewerLib FO_GEOMETRY_VIEWER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS ClientLib CommonLib)

    AddCoreStaticLibrary(MapperLib FO_MAPPER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS AnimationViewerLib ParticleViewerLib GeometryViewerLib ClientLib CommonLib $<$<BOOL:${FO_ANGELSCRIPT_SCRIPTING}>:AngelScriptScripting> $<$<BOOL:${FO_NATIVE_SCRIPTING}>:NativeScripting>)
endif()

if(FO_BUILD_BAKER_LIB)
    AddCoreStaticLibrary(BakerLib FO_BAKER_SOURCE
        APPEND_TO_GROUP FO_CORE_LIBS_GROUP
        LINK_LIBS ClientLib CommonLib ${FO_BAKER_SYSTEM_LIBS} ${FO_BAKER_LIBS} $<$<BOOL:${FO_ANGELSCRIPT_SCRIPTING}>:AngelScriptScripting> $<$<BOOL:${FO_NATIVE_SCRIPTING}>:NativeScripting> $<$<BOOL:${FO_HAVE_AGENT_BAKER}>:AgentLib>)
endif()
