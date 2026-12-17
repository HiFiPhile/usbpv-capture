execute_process(COMMAND "${EXE}" --help
  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0 OR output MATCHES "--library" OR NOT output MATCHES "--speed auto"
    OR NOT output MATCHES "--io MASK" OR NOT output MATCHES "--trigger-io")
  message(FATAL_ERROR "Unexpected native-only help: ${result}\n${output}\n${error}")
endif()

foreach(bad IN ITEMS "--io;4" "--io;-1" "--trigger-io;2:rising" "--trigger-io;1:bad"
    "--speed;super" "--trigger-io;falling")
  execute_process(COMMAND "${EXE}" capture --speed auto --output "${EXE}" ${bad}
    RESULT_VARIABLE result OUTPUT_VARIABLE output)
  if(NOT result EQUAL 2 OR NOT output MATCHES "\"code\":\"usage\"")
    message(FATAL_ERROR "Unexpected argument handling for ${bad}: ${output}")
  endif()
endforeach()

# Removed backend selection must fail at argument parsing, before opening
# hardware or creating capture files, for both entry points.
foreach(command IN ITEMS list capture)
  set(args)
  if(command STREQUAL "capture")
    set(args --speed high --output "${CMAKE_CURRENT_BINARY_DIR}/cli-rejected.pcapng")
  endif()
  execute_process(COMMAND "${EXE}" "${command}" ${args} --library missing-vendor-library
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(NOT result EQUAL 2 OR NOT output MATCHES "\"code\":\"usage\"")
    message(FATAL_ERROR "${command} accepted legacy selection: ${result}\n${output}\n${error}")
  endif()
endforeach()
