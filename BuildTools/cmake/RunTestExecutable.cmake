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

# Catch2 shuffles the tests before it cuts them into shards. One seed for all shards keeps the cuts disjoint; with
# seeds of their own some tests would run twice and others never
string(RANDOM LENGTH 8 ALPHABET 123456789 test_shard_seed)

function(run_test_process shard_index shard_log)
    set(test_args)

    if(test_shard_count GREATER 1)
        set(test_args --shard-count ${test_shard_count} --shard-index ${shard_index} --rng-seed ${test_shard_seed})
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
        string(REGEX MATCH "test cases:[ \t]+([0-9]+)[ \t]*\\|[ \t]+([0-9]+) passed[ \t]*\\|[ \t]+([0-9]+) skipped[\r\n]+assertions:[ \t]+([0-9]+)[ \t]*\\|[ \t]+([0-9]+) passed[\r\n]*$" test_summary "${test_output}")

        if(NOT "${test_summary}" STREQUAL "")
            set(total_cases "${CMAKE_MATCH_1}")
            set(passed_cases "${CMAKE_MATCH_2}")
            set(skipped_cases "${CMAKE_MATCH_3}")
            set(total_assertions "${CMAKE_MATCH_4}")
            set(passed_assertions "${CMAKE_MATCH_5}")
            math(EXPR accounted_cases "${passed_cases} + ${skipped_cases}")

            if(NOT total_cases EQUAL accounted_cases OR passed_cases LESS 1 OR
                NOT total_assertions EQUAL passed_assertions OR passed_assertions LESS 1)
                set(test_summary "")
            endif()
        endif()
    endif()

    if("${test_summary}" STREQUAL "")
        message(FATAL_ERROR "Test executable exited successfully without a Catch2 summary of success. Full output: ${shard_log}")
    endif()

    string(STRIP "${test_summary}" test_summary)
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
