# The first four stages share a profile. Prediction starts with a fresh one.
foreach(stage add change remove check predict)
    execute_process(COMMAND "${PROGRAM}" "${IM}" "${stage}" RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "User word test failed at ${stage} (${status})")
    endif()
endforeach()
