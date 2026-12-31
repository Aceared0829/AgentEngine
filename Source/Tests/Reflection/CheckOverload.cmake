if(NOT DEFINED HOST OR NOT DEFINED MODE OR NOT DEFINED INPUT)
    message(FATAL_ERROR "HOST, MODE and INPUT are required")
endif()

execute_process(COMMAND "${HOST}" test "${MODE}" --input "${INPUT}"
    RESULT_VARIABLE Status OUTPUT_VARIABLE Out ERROR_VARIABLE Err)
if(NOT Status EQUAL 0)
    message(FATAL_ERROR "Overload ${MODE} failed (${Status}): ${Out} ${Err}")
endif()
string(FIND "${Out}\n${Err}" "${MODE}:example" Index)
if(Index EQUAL -1)
    message(FATAL_ERROR "Overload ${MODE} missing '${MODE}:example': ${Out} ${Err}")
endif()
