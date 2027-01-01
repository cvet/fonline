cmake_minimum_required(VERSION 3.22)

# Build packages and extend through AddStageHook(Packages Pre|Post <macro-name>)

# Packaging
StatusMessage("Packages:")

foreach(package ${FO_PACKAGES})
    StatusMessage("+ Package ${package}")

    SetValue(packageBaseCommands
        ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/package.py"
        -maincfg "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MAIN_CONFIG}"
        -buildhash "${FO_BUILD_HASH}"
        -devname "${FO_DEV_NAME}"
        -nicename "${FO_NICE_NAME}")

    AddCommandTarget(MakePackage-${package}
        COMMAND_ARGS COMMAND ${CMAKE_COMMAND} -E rm -rf "${FO_OUTPUT_PATH}/${FO_DEV_NAME}-${package}"
        WORKING_DIRECTORY ${FO_OUTPUT_PATH}
        COMMENT "Make package ${package}")

    if(TARGET FOnlineResourcePackHash)
        add_dependencies(MakePackage-${package} FOnlineResourcePackHash)
    endif()

    foreach(entry ${Package_${package}_Parts})
        SetValue(packageCommands ${packageBaseCommands})

        StringReplace("," ";" entry ${entry})
        ListGet(entry 0 target)
        ListGet(entry 1 platform)
        ListGet(entry 2 arch)
        ListGet(entry 3 pack)
        ListGet(entry 4 customConfig)
        ListGet(entry 5 binaryOutputPostfix)

        AppendList(packageCommands -target "${target}")
        AppendList(packageCommands -platform "${platform}")
        AppendList(packageCommands -arch "${arch}")
        AppendList(packageCommands -pack "${pack}")

        if(customConfig)
            SetValue(config ${customConfig})
        else()
            SetValue(config ${Package_${package}_Config})
        endif()

        AppendList(packageCommands -config "${config}")

        AppendList(packageCommands -input "${FO_OUTPUT_PATH}")

        # A server package distributes the client runtimes for every client variant of the same
        # package. Declaring them here is what makes a variant that never got built fail the
        # packaging instead of silently leaving those players unable to update
        if("${target}" STREQUAL "Server")
            foreach(siblingEntry ${Package_${package}_Parts})
                StringReplace("," ";" siblingEntry ${siblingEntry})
                ListGet(siblingEntry 0 siblingTarget)
                ListGet(siblingEntry 1 siblingPlatform)
                ListGet(siblingEntry 2 siblingArch)
                ListGet(siblingEntry 5 siblingPostfix)

                # Every client variant is declared; the packager drops the platforms that never fetch
                # native modules, so that rule lives next to the rest of its platform knowledge
                if("${siblingTarget}" STREQUAL "Client")
                    AppendList(packageCommands -expect-client-runtime "${siblingPlatform}:${siblingArch}:${siblingPostfix}")
                endif()
            endforeach()
        endif()

        if(NOT "${binaryOutputPostfix}" STREQUAL "")
            AppendList(packageCommands -binary-output-postfix "${binaryOutputPostfix}")
        endif()

        AppendList(packageCommands -output "${FO_OUTPUT_PATH}/${FO_DEV_NAME}-${package}")

        StatusMessage("  ${target} for ${platform}-${arch} in ${pack} with ${config} config")
        AddCustomCommand(TARGET MakePackage-${package} POST_BUILD
            COMMAND ${packageCommands})
    endforeach()

    ListLength(Package_${package}_IncludeSourceGlobs packageIncludeCount)
    if(packageIncludeCount GREATER 0)
        MathExpr(packageIncludeLastIndex "${packageIncludeCount} - 1")

        foreach(includeIndex RANGE 0 ${packageIncludeLastIndex})
            ListGet(Package_${package}_IncludeSourceGlobs ${includeIndex} includeSourceGlob)
            ListGet(Package_${package}_IncludeTargetPaths ${includeIndex} includeTargetPath)

            StatusMessage("  Include ${includeSourceGlob} in ${includeTargetPath}")
            AddCustomCommand(TARGET MakePackage-${package} POST_BUILD
                COMMAND ${Python3_EXECUTABLE}
                    "${CMAKE_CURRENT_SOURCE_DIR}/${FO_ENGINE_ROOT}/BuildTools/package.py"
                    include
                    -maincfg "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MAIN_CONFIG}"
                    -config "${Package_${package}_Config}"
                    -input "${FO_OUTPUT_PATH}"
                    -source "${includeSourceGlob}"
                    -output "${FO_OUTPUT_PATH}/${FO_DEV_NAME}-${package}"
                    -target "${includeTargetPath}"
                    -singlezip "${FO_OUTPUT_PATH}/${FO_DEV_NAME}-${package}/${FO_DEV_NAME}-${package}.zip")
        endforeach()
    endif()
endforeach()
