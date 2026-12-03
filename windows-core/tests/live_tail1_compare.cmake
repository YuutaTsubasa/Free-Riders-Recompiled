# Gate-only: never configures or builds. TAIL1 bits must not change WARP pixels or tap replay.
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef run)
set(OUTPUT_DIR "${OUTPUT_DIR}/${run}")
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
foreach(mode IN ITEMS none all)
  set(output "${OUTPUT_DIR}/${mode}.bin")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "CORE_LIVE_TAIL1=${mode}" "CORE_LIVE_L4E=all" "CORE_LIVE_L4E_CHECK=1" "CORE_LIVE_L4C=all"
    "CORE_PSO_LIBRARY=off" "CORE_PSO_MANIFEST=off" "CORE_PSO_MANIFEST_SHIPPED=off" "CORE_PSO_GAP_FILE=off"
    "CORE_LIVE_PSO_RECORD=off" "CORE_LIVE_PSO_POLICY=wait"
    "${FIXTURE}" --warp "${output}"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
  if(NOT result STREQUAL "0" OR err MATCHES "LIVE l4c_check_mismatch")
    message(FATAL_ERROR "TAIL1 ${mode} WARP/replay failed: ${result}\n${out}\n${err}")
  endif()
  file(SIZE "${output}" size)
  if(size EQUAL 0)
    message(FATAL_ERROR "TAIL1 empty ${mode} transcript")
  endif()
  if(mode STREQUAL "none")
    set(baseline "${output}")
  else()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${baseline}" "${output}" RESULT_VARIABLE different)
    if(NOT different STREQUAL "0")
      message(FATAL_ERROR "TAIL1 none/${mode} pixels differ; retained ${OUTPUT_DIR}")
    endif()
  endif()
endforeach()
# The tap recorded without TAIL1 must replay to the same pixels with TAIL1 on.
set(replay "${OUTPUT_DIR}/replay-all")
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
  "CORE_LIVE_TAIL1=all" "CORE_LIVE_L4E=all" "CORE_LIVE_L4E_CHECK=1" "CORE_LIVE_L4C=all"
  "CORE_SHADER_CACHE=${OUTPUT_DIR}/shared-all.cache"
  "CORE_PSO_LIBRARY=off" "CORE_PSO_MANIFEST=off" "CORE_PSO_MANIFEST_SHIPPED=off" "CORE_PSO_GAP_FILE=off"
  "CORE_LIVE_PSO_RECORD=off" "CORE_LIVE_PSO_POLICY=wait"
  "${FIXTURE}" --replay "${baseline}.artifacts/tap/stream.livetap" "${replay}"
  RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
if(NOT result STREQUAL "0" OR err MATCHES "LIVE l4c_check_mismatch")
  message(FATAL_ERROR "TAIL1 tap replay failed: ${result}\n${out}\n${err}")
endif()
foreach(kind IN ITEMS native output)
  if(kind STREQUAL "native")
    set(suffix "-native")
  else()
    set(suffix "")
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${baseline}.artifacts/${kind}.png" "${replay}/frame-1${suffix}.png" RESULT_VARIABLE different)
  if(NOT different STREQUAL "0")
    message(FATAL_ERROR "TAIL1 tap replay ${kind} pixels differ; retained ${OUTPUT_DIR}")
  endif()
endforeach()
