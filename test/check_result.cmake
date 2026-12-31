execute_process(
  COMMAND "${SOLVER}" solve "${INPUT}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE result
  OUTPUT_STRIP_TRAILING_WHITESPACE
)

if(NOT status STREQUAL "0" OR NOT result STREQUAL EXPECTED)
  message(FATAL_ERROR
    "${INPUT} expected ${EXPECTED}, got '${result}' (exit ${status})")
endif()
