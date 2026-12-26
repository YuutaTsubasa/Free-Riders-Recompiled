# Gate-only: never configures or builds.
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef run)
set(OUTPUT_DIR "${OUTPUT_DIR}/${run}")
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
foreach(mode IN ITEMS none all writer_clean stream_pool narrow2 off)
  set(output "${OUTPUT_DIR}/${mode}.bin")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "CORE_LIVE_L4E=${mode}" "CORE_LIVE_L4E_CHECK=1" "CORE_LIVE_L4C=all"
    "CORE_PSO_LIBRARY=off" "CORE_PSO_MANIFEST=off" "CORE_PSO_MANIFEST_SHIPPED=off" "CORE_PSO_GAP_FILE=off"
    "CORE_LIVE_PSO_RECORD=off" "CORE_LIVE_PSO_POLICY=wait"
    "${FIXTURE}" --warp "${output}"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
  if(NOT result STREQUAL "0" OR err MATCHES "LIVE l4c_check_mismatch")
    message(FATAL_ERROR "L4E ${mode} WARP/replay failed: ${result}\n${out}\n${err}")
  endif()
  file(SIZE "${output}" size)
  if(size EQUAL 0)
    message(FATAL_ERROR "L4E empty ${mode} transcript")
  endif()
  if(mode STREQUAL "none")
    set(baseline "${output}")
  else()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${baseline}" "${output}" RESULT_VARIABLE different)
    if(NOT different STREQUAL "0")
      message(FATAL_ERROR "L4E none/${mode} pixels differ; retained ${OUTPUT_DIR}")
    endif()
  endif()
endforeach()
foreach(mode IN ITEMS none all)
  set(replay "${OUTPUT_DIR}/shared-replay-${mode}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "CORE_LIVE_L4E=${mode}" "CORE_LIVE_L4E_CHECK=1" "CORE_LIVE_L4C=all"
    "CORE_SHADER_CACHE=${OUTPUT_DIR}/shared-${mode}.cache"
    "CORE_PSO_LIBRARY=off" "CORE_PSO_MANIFEST=off" "CORE_PSO_MANIFEST_SHIPPED=off" "CORE_PSO_GAP_FILE=off"
    "CORE_LIVE_PSO_RECORD=off" "CORE_LIVE_PSO_POLICY=wait"
    "${FIXTURE}" --replay "${baseline}.artifacts/tap/stream.livetap" "${replay}"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 170)
  if(NOT result STREQUAL "0" OR err MATCHES "LIVE l4c_check_mismatch")
    message(FATAL_ERROR "L4E shared tap ${mode} failed: ${result}\n${out}\n${err}")
  endif()
  foreach(kind IN ITEMS native output)
    if(kind STREQUAL "native")
      set(suffix "-native")
    else()
      set(suffix "")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${baseline}.artifacts/${kind}.png" "${replay}/frame-1${suffix}.png" RESULT_VARIABLE different)
    if(NOT different STREQUAL "0")
      message(FATAL_ERROR "L4E shared tap ${mode} ${kind} pixels differ; retained ${OUTPUT_DIR}")
    endif()
  endforeach()
endforeach()
