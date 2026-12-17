function(replay name serial expected)
  set(speed auto)
  set(current full)
  if(serial STREQUAL "PRE")
    set(speed fs_pre)
    set(current low)
  endif()
  string(RANDOM LENGTH 10 suffix)
  set(path "${CMAKE_CURRENT_BINARY_DIR}/${name}-${suffix}.pcapng")
  execute_process(COMMAND "${EXE}" capture --serial "${serial}" --output "${path}"
      --speed "${speed}" --flush-ms 0 --duration 0.01 ${ARGN}
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(NOT result EQUAL expected OR NOT output MATCHES "\"current_speed\":\"${current}\"")
    message(FATAL_ERROR "${name}: exit ${result}\n${output}\n${error}")
  endif()
  file(READ "${path}.events.jsonl" events)
  file(READ "${path}.summary.json" summary)
  file(READ "${path}" pcap HEX)
  file(REMOVE "${path}" "${path}.events.jsonl" "${path}.summary.json")
  set(events "${events}" PARENT_SCOPE)
  set(summary "${summary}" PARENT_SCOPE)
  set(pcap "${pcap}" PARENT_SCOPE)
endfunction()

replay(pre PRE 0 --accept 15:1)
if(NOT summary MATCHES "\"low_packets\":3," OR NOT summary MATCHES "\"speed\":\"fs_pre\""
    OR NOT pcap MATCHES "01000000........25010000.*698fa8.*c355505633e90501a5c776.*d2000000")
  message(FATAL_ERROR "missing low-speed IN/DATA0/ACK or wrong interface: ${summary}")
endif()
replay(pre-nak PRE 0 --accept "*:1" --include-nak)
if(NOT summary MATCHES "\"low_packets\":5," OR NOT pcap MATCHES "d2000000.*698fa8.*5a000000")
  message(FATAL_ERROR "incomplete low-speed NAK poll: ${summary}")
endif()
replay(pre-drop PRE 0 --drop "15:*" --include-nak)
if(NOT summary MATCHES "\"packets\":0,")
  message(FATAL_ERROR "filtered low-speed packets leaked: ${summary}")
endif()

replay(trigger TEST 0 --trigger-io 0:rising --io 2)
if(NOT summary MATCHES "\"io_mask\":3" OR NOT summary MATCHES "\"triggered\":true"
    OR NOT summary MATCHES "\"before_trigger\":2" OR NOT summary MATCHES "\"packets\":3,"
    OR NOT summary MATCHES "\"io_events\":1" OR NOT events MATCHES "\"ticks\":12,"
    OR NOT events MATCHES "\"levels\":\\[1,0\\],\"changed\":\\[true,false\\]"
    OR NOT events MATCHES "\"previous_speed\":\"full\"")
  message(FATAL_ERROR "trigger or speed event failed\n${summary}\n${events}")
endif()
# IDBs use link types 295, 294, 293. Each 36-byte EPB references the
# interface for its packet speed in the observed order full, low, high.
if(NOT pcap MATCHES "01000000........27010000.*01000000........26010000.*01000000........25010000.*060000002400000001000000.*060000002400000002000000.*060000002400000000000000")
  message(FATAL_ERROR "wrong auto-speed pcapng interfaces: ${pcap}")
endif()
replay(falling TEST 0 --trigger-io 0:falling)
if(NOT summary MATCHES "\"io_mask\":1" OR NOT summary MATCHES "\"before_trigger\":0"
    OR NOT summary MATCHES "\"packets\":4," OR NOT events MATCHES "\"ticks\":6,")
  message(FATAL_ERROR "falling edge failed: ${summary}\n${events}")
endif()
replay(armed TEST 7 --trigger-io 1:any)
if(NOT summary MATCHES "trigger_not_seen" OR NOT summary MATCHES "\"packets\":0," OR events)
  message(FATAL_ERROR "unexpected trigger: ${summary}\n${events}")
endif()
replay(loss LOSS 7 --io 3)
if(NOT summary MATCHES "duration_with_loss" OR NOT summary MATCHES "\"device_overflows\":1"
    OR NOT summary MATCHES "\"device_lost_events\":2"
    OR NOT summary MATCHES "\"device_dropped_packets\":257" OR NOT summary MATCHES "\"io_events\":2"
    OR NOT events MATCHES "\"lost\":2," OR NOT events MATCHES "\"packets\":257")
  message(FATAL_ERROR "unreported loss: ${summary}\n${events}")
endif()
