# Gate-only comparison of existing fixtures, including resolve/refresh/error paths.
if(NOT DEFINED SWITCH)
  set(SWITCH CORE_LIVE_L4D)
endif()
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef run)
set(root "${OUTPUT_DIR}/${run}")
file(MAKE_DIRECTORY "${root}")
foreach(mode IN ITEMS none all)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "${SWITCH}=${mode}"
    "CORE_PSO_LIBRARY=off" "CORE_PSO_MANIFEST=off" "CORE_PSO_MANIFEST_SHIPPED=off" "CORE_PSO_GAP_FILE=off" "CORE_LIVE_PSO_RECORD=off" "CORE_LIVE_PSO_POLICY=wait"
    "${FIXTURE}" --warp "${root}/${mode}.bin" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "${SWITCH} existing fixture ${mode} failed: ${result}\n${out}\n${err}")
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${root}/none.bin" "${root}/all.bin" RESULT_VARIABLE difference)
if(NOT difference STREQUAL "0")
  message(FATAL_ERROR "${SWITCH} existing fixture bytes differ; retained ${root}")
endif()
