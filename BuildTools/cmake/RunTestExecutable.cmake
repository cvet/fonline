foreach(required_var TEST_EXECUTABLE TEST_WORKING_DIRECTORY TEST_LOG)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "RunTestExecutable requires ${required_var}")
    endif()
endforeach()

get_filename_component(test_log_dir "${TEST_LOG}" DIRECTORY)
file(MAKE_DIRECTORY "${test_log_dir}")

# The tools keep their preferences in the per-user data store, which concurrent test runs of one user on one host
# would share, so each run gets a user-data root of its own beside its log
set(test_user_data "${test_log_dir}/UserData")
file(MAKE_DIRECTORY "${test_user_data}")
set(ENV{XDG_DATA_HOME} "${test_user_data}")

# FO_TEST_SHARD_COUNT splits the run into that many Catch2 shards, each in a process of its own, so a sanitizer
# runtime whose memory only grows over the process lifetime starts fresh for every shard; every test still runs
set(test_shard_count 1)

if(DEFINED ENV{FO_TEST_SHARD_COUNT} AND NOT "$ENV{FO_TEST_SHARD_COUNT}" STREQUAL "")
    set(test_shard_count "$ENV{FO_TEST_SHARD_COUNT}")

    if(NOT test_shard_count MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "FO_TEST_SHARD_COUNT must be a positive integer, got '${test_shard_count}'")
    endif()
endif()

function(run_test_process shard_index shard_log)
    set(test_args)

    if(test_shard_count GREATER 1)
        set(test_args --shard-count ${test_shard_count} --shard-index ${shard_index})
    endif()

    execute_process(
        COMMAND "${TEST_EXECUTABLE}" ${test_args}
        WORKING_DIRECTORY "${TEST_WORKING_DIRECTORY}"
        RESULT_VARIABLE test_result
        OUTPUT_FILE "${shard_log}"
        ERROR_FILE "${shard_log}")

    file(READ "${shard_log}" test_output)

    if(NOT "${test_result}" STREQUAL "0")
        message("${test_output}")
        message(FATAL_ERROR "Test executable failed with exit code ${test_result}. Full output: ${shard_log}")
    endif()

    string(REGEX MATCH "All tests passed \\([^\r\n]*\\)" test_summary "${test_output}")

    if("${test_summary}" STREQUAL "")
        string(REGEX MATCH "test cases:[ ]+[0-9]+ \\|[ ]+[0-9]+ passed \\|[ ]+[0-9]+ skipped" test_summary "${test_output}")
    endif()

    if("${test_summary}" STREQUAL "")
        message(FATAL_ERROR "Test executable exited successfully without a Catch2 summary. Full output: ${shard_log}")
    endif()

    message(STATUS "${test_summary}")
    message(STATUS "Full test output: ${shard_log}")
endfunction()

if(test_shard_count EQUAL 1)
    run_test_process(0 "${TEST_LOG}")
else()
    get_filename_component(test_log_name "${TEST_LOG}" NAME_WLE)
    get_filename_component(test_log_ext "${TEST_LOG}" LAST_EXT)
    math(EXPR last_shard_index "${test_shard_count} - 1")

    foreach(shard_index RANGE ${last_shard_index})
        message(STATUS "Test shard ${shard_index} of ${test_shard_count}")
        run_test_process(${shard_index} "${test_log_dir}/${test_log_name}-shard${shard_index}${test_log_ext}")
    endforeach()
endif()

if(NOT DEFINED TEST_ISOLATED_TIMEOUT_SECONDS)
    set(TEST_ISOLATED_TIMEOUT_SECONDS 45)
endif()

if(NOT "${TEST_ISOLATED_TIMEOUT_SECONDS}" MATCHES "^[1-9][0-9]*$" OR TEST_ISOLATED_TIMEOUT_SECONDS GREATER 45)
    message(FATAL_ERROR "TEST_ISOLATED_TIMEOUT_SECONDS must be an integer between 1 and 45")
endif()

set(isolated_test_cases
    DataBaseInactivePanicCallbackCanRestore
    DataBaseInactivePanicCallbackCanAwaitFailedRead
    DataBaseInactivePanicDecisionSurvivesConcurrentStart
    DataBaseDirectRestoreDuringConcurrentOplogAppend
    DataBaseRestoreInsideAppliedBackendWritePreservesBothChanges
    DataBaseIndependentRecoveriesPreserveRecordAndJournal
    DataBaseRecoveryOwnerDoesNotBlockCommitHookCycle
    DataBaseRecoveryCommitHookWaitsForIndependentRecovery
    DataBaseRestoreKeepsAppendDuringLogCleanup
    DataBaseOldCleanupPreservesNewRecoveryProgress)

foreach(isolated_test_case IN LISTS isolated_test_cases)
    set(isolated_test_log "${TEST_LOG}.${isolated_test_case}.log")

    execute_process(
        COMMAND "${TEST_EXECUTABLE}" "${isolated_test_case}" --reporter console --colour-mode none
        WORKING_DIRECTORY "${TEST_WORKING_DIRECTORY}"
        TIMEOUT "${TEST_ISOLATED_TIMEOUT_SECONDS}"
        RESULT_VARIABLE isolated_test_result
        OUTPUT_FILE "${isolated_test_log}"
        ERROR_FILE "${isolated_test_log}")

    file(READ "${isolated_test_log}" isolated_test_output)

    if(NOT "${isolated_test_result}" STREQUAL "0")
        message("${isolated_test_output}")
        message(FATAL_ERROR "Isolated test ${isolated_test_case} failed or timed out: ${isolated_test_result}. Full output: ${isolated_test_log}")
    endif()

    string(FIND "${isolated_test_output}" "Filters: \"${isolated_test_case}\"" isolated_filter_position)
    string(REGEX MATCH "All tests passed \\([1-9][0-9]* assertions? in 1 test case\\)" isolated_test_summary "${isolated_test_output}")

    if(isolated_filter_position EQUAL -1 OR "${isolated_test_summary}" STREQUAL "")
        message("${isolated_test_output}")
        message(FATAL_ERROR "Isolated test ${isolated_test_case} did not report one passing test case with assertions. Full output: ${isolated_test_log}")
    endif()

    message(STATUS "${isolated_test_case}: ${isolated_test_summary}")
    message(STATUS "Full isolated test output: ${isolated_test_log}")
endforeach()
