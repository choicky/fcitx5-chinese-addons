# Each process opens the previous process's private profile from scratch.
foreach(stage add change remove check)
    execute_process(COMMAND "${PROGRAM}" "${IM}" "${stage}" RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "User word test failed at ${stage} (${status})")
    endif()
endforeach()
