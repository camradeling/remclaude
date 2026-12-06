file(SHA256 "${INPUT}" actual_hash)
if(NOT actual_hash STREQUAL SHA256)
    message(FATAL_ERROR "Whisper source model checksum mismatch: ${actual_hash}")
endif()

execute_process(
    COMMAND "${QUANTIZER}" "${INPUT}" "${OUTPUT}.tmp" "${QUANTIZATION}"
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT status STREQUAL "0")
    file(REMOVE "${OUTPUT}.tmp")
    message(FATAL_ERROR "Whisper quantization failed (${status})\n${output}\n${errors}")
endif()
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
