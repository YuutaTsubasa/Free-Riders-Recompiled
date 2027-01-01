# Gate-only fixture comparison; never configures or builds.
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
foreach(mode IN ITEMS none all)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "CORE_LIVE_L4B=${mode}" "CORE_LIVE_PSO_POLICY=wait"
    "CORE_PSO_LIBRARY=" "CORE_PSO_MANIFEST_SHIPPED=" "CORE_PSO_GAP_FILE=" "CORE_LIVE_PSO_RECORD="
    "${FIXTURE}" --warp "${OUTPUT_DIR}/${mode}.bin" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "L4B ${mode} L${LEVEL} fixture failed: ${result}\n${out}\n${err}")
  endif()
  file(SIZE "${OUTPUT_DIR}/${mode}.bin" size)
  if(size EQUAL 0)
    message(FATAL_ERROR "L4B ${mode} fixture produced no readbacks")
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${OUTPUT_DIR}/none.bin" "${OUTPUT_DIR}/all.bin" RESULT_VARIABLE difference)
if(NOT difference STREQUAL "0")
  message(FATAL_ERROR "L4B none/all readbacks differ; transcripts retained at ${OUTPUT_DIR}")
endif()
message(STATUS "L4B none/all L${LEVEL} readbacks are byte-identical (${size} bytes)")
