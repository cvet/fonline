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

# FO_TEST_SHARD_JOBS lets that many shards run at the same time
set(test_shard_jobs 1)

if(DEFINED ENV{FO_TEST_SHARD_JOBS} AND NOT "$ENV{FO_TEST_SHARD_JOBS}" STREQUAL "")
    set(test_shard_jobs "$ENV{FO_TEST_SHARD_JOBS}")

    if(NOT test_shard_jobs MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "FO_TEST_SHARD_JOBS must be a positive integer, got '${test_shard_jobs}'")
    endif()
endif()

# Catch2 shuffles the tests before it cuts them into shards. One seed for all shards keeps the cuts disjoint; with
# seeds of their own some tests would run twice and others never
if(DEFINED TEST_SHARD_SEED)
    set(test_shard_seed "${TEST_SHARD_SEED}")
else()
    string(RANDOM LENGTH 8 ALPHABET 123456789 test_shard_seed)
endif()

function(run_test_process shard_index shard_log)
    set(test_args)

    if(test_shard_count GREATER 1)
        set(test_args --shard-count ${test_shard_count} --shard-index ${shard_index} --rng-seed ${test_shard_seed})
        file(MAKE_DIRECTORY "${test_user_data}/shard${shard_index}")
        set(ENV{XDG_DATA_HOME} "${test_user_data}/shard${shard_index}")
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

    # The stdout of a parallel shard is a pipe that nobody reads, so the result goes to stderr
    message("${test_summary}")
    message("Full test output: ${shard_log}")
endfunction()

get_filename_component(test_log_name "${TEST_LOG}" NAME_WLE)
get_filename_component(test_log_ext "${TEST_LOG}" LAST_EXT)

function(run_test_shard shard_index)
    message("Test shard ${shard_index} of ${test_shard_count}")
    run_test_process(${shard_index} "${test_log_dir}/${test_log_name}-shard${shard_index}${test_log_ext}")
endfunction()

if(DEFINED TEST_SHARD_INDEX)
    run_test_shard(${TEST_SHARD_INDEX})
elseif(test_shard_count EQUAL 1)
    run_test_process(0 "${TEST_LOG}")
elseif(test_shard_jobs EQUAL 1)
    math(EXPR last_shard_index "${test_shard_count} - 1")

    foreach(shard_index RANGE ${last_shard_index})
        run_test_shard(${shard_index})
    endforeach()
else()
    # The commands of one execute_process run at the same time, so each batch starts this script once per shard
    set(first_shard_index 0)
    set(failed_shards)

    while(first_shard_index LESS test_shard_count)
        set(batch_commands)
        set(batch_shards)

        foreach(batch_offset RANGE 1 ${test_shard_jobs})
            math(EXPR shard_index "${first_shard_index} + ${batch_offset} - 1")

            if(shard_index LESS test_shard_count)
                list(APPEND batch_shards ${shard_index})
                list(APPEND batch_commands
                    COMMAND "${CMAKE_COMMAND}"
                    "-DTEST_EXECUTABLE=${TEST_EXECUTABLE}"
                    "-DTEST_WORKING_DIRECTORY=${TEST_WORKING_DIRECTORY}"
                    "-DTEST_LOG=${TEST_LOG}"
                    "-DTEST_SHARD_INDEX=${shard_index}"
                    "-DTEST_SHARD_SEED=${test_shard_seed}"
                    -P "${CMAKE_CURRENT_LIST_FILE}")
            endif()
        endforeach()

        execute_process(${batch_commands} RESULTS_VARIABLE batch_results)

        foreach(shard_index batch_result IN ZIP_LISTS batch_shards batch_results)
            if(NOT "${batch_result}" STREQUAL "0")
                list(APPEND failed_shards ${shard_index})
            endif()
        endforeach()

        math(EXPR first_shard_index "${first_shard_index} + ${test_shard_jobs}")
    endwhile()

    if(NOT "${failed_shards}" STREQUAL "")
        list(JOIN failed_shards ", " failed_shards_text)
        message(FATAL_ERROR "Failed test shards: ${failed_shards_text}")
    endif()
endif()
