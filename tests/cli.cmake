cmake_minimum_required(VERSION 3.16)
file(REMOVE_RECURSE "${ROOT}")
file(MAKE_DIRECTORY "${ROOT}")

function(replay_plan plan)
    execute_process(COMMAND "${PROGRAM}" "${plan}" ${ARGN}
        RESULT_VARIABLE code OUTPUT_VARIABLE result ERROR_VARIABLE failure)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Replay failed: ${failure}")
    endif()
    set(result "${result}" PARENT_SCOPE)
endfunction()

function(replay)
    replay_plan("${CASE}" ${ARGN})
    set(result "${result}" PARENT_SCOPE)
endfunction()

replay(--output "${ROOT}/direct")
replay(--output "${ROOT}/partial" --stop-after ramp)
if(NOT result MATCHES "completed_phases=1 time_ms=8000")
    message(FATAL_ERROR "Unexpected checkpoint boundary: ${result}")
endif()
replay(--output "${ROOT}/resumed" --resume "${ROOT}/partial/checkpoint.txt")
if(NOT result MATCHES "completed_phases=3 time_ms=49500")
    message(FATAL_ERROR "Unexpected resumed boundary: ${result}")
endif()

foreach(member summary.csv patches.csv field.csv checkpoint.txt)
    file(SHA256 "${ROOT}/direct/${member}" expected)
    file(SHA256 "${ROOT}/resumed/${member}" actual)
    if(NOT expected STREQUAL actual)
        message(FATAL_ERROR "${member} differs after resuming")
    endif()
endforeach()

file(READ "${ROOT}/resumed/summary.csv" summary)
file(READ "${ROOT}/resumed/patches.csv" patches)
if(NOT summary MATCHES "ramp,0,8000,pack,6," OR NOT summary MATCHES "settle,27500,49500,case,15,")
    message(FATAL_ERROR "Missing audited phase/zone rows")
endif()
if(NOT patches MATCHES "hold,west_panel,west,0,16,convection,-")
    message(FATAL_ERROR "Missing outgoing cooling transfer")
endif()
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/resumed"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "output already exists")
    message(FATAL_ERROR "An existing output was not rejected")
endif()
file(SHA256 "${ROOT}/resumed/checkpoint.txt" after)
if(NOT after STREQUAL expected)
    message(FATAL_ERROR "Existing checkpoint changed after a rejected publish")
endif()

file(READ "${ROOT}/partial/checkpoint.txt" damaged)
string(REPLACE "cursor 1" "cursor 0" damaged "${damaged}")
file(WRITE "${ROOT}/damaged.txt" "${damaged}")
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/fault"
    --resume "${ROOT}/damaged.txt" RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "checksum mismatch" OR EXISTS "${ROOT}/fault")
    message(FATAL_ERROR "A damaged checkpoint was accepted or produced an output")
endif()
file(MAKE_DIRECTORY "${ROOT}/reserved.pending")
file(WRITE "${ROOT}/reserved.pending/owner" "another writer")
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/reserved"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "pending output already exists" OR
    NOT EXISTS "${ROOT}/reserved.pending/owner" OR EXISTS "${ROOT}/reserved")
    message(FATAL_ERROR "Output reservation was not respected")
endif()

# --- Plan amendment: reschedule the calendar from the ramp checkpoint ------
get_filename_component(fixtures "${CASE}" DIRECTORY)
set(REVISED "${fixtures}/rack-rescheduled.plan")

replay(--output "${ROOT}/amended" --resume "${ROOT}/partial/checkpoint.txt" --amend "${REVISED}")
if(NOT result MATCHES "completed_phases=3 time_ms=49500")
    message(FATAL_ERROR "Unexpected amended boundary: ${result}")
endif()
replay_plan("${REVISED}" --output "${ROOT}/continuous")
foreach(member summary.csv patches.csv field.csv checkpoint.txt)
    file(SHA256 "${ROOT}/amended/${member}" expected)
    file(SHA256 "${ROOT}/continuous/${member}" actual)
    if(NOT expected STREQUAL actual)
        message(FATAL_ERROR "${member} differs between amendment and continuous replay")
    endif()
endforeach()

# The sealed ramp rows survive the amendment item by item.
file(READ "${ROOT}/direct/summary.csv" direct_summary)
file(READ "${ROOT}/amended/summary.csv" amended_summary)
string(REPLACE "\n" ";" direct_rows "${direct_summary}")
string(REPLACE "\n" ";" amended_rows "${amended_summary}")
list(FILTER direct_rows INCLUDE REGEX "^ramp,")
list(FILTER amended_rows INCLUDE REGEX "^ramp,")
if(NOT direct_rows STREQUAL amended_rows)
    message(FATAL_ERROR "Ramp certificate rows changed after amendment")
endif()
file(READ "${ROOT}/direct/patches.csv" direct_patches)
file(READ "${ROOT}/amended/patches.csv" amended_patches)
string(REPLACE "\n" ";" direct_rows "${direct_patches}")
string(REPLACE "\n" ";" amended_rows "${amended_patches}")
list(FILTER direct_rows INCLUDE REGEX "^ramp,")
list(FILTER amended_rows INCLUDE REGEX "^ramp,")
if(NOT direct_rows STREQUAL amended_rows)
    message(FATAL_ERROR "Ramp patch rows changed after amendment")
endif()
if(NOT amended_summary MATCHES "hold,8000,32000,pack,16," OR
   NOT amended_summary MATCHES "settle,32000,49500,pack,12,")
    message(FATAL_ERROR "Rescheduled phases missing from the amended summary")
endif()

# The amended checkpoint now belongs to the revised plan: the old entry keeps
# working with it as the base, and the superseded original is refused.
replay_plan("${REVISED}" --output "${ROOT}/resealed" --resume "${ROOT}/amended/checkpoint.txt")
file(SHA256 "${ROOT}/amended/checkpoint.txt" sealed)
file(SHA256 "${ROOT}/resealed/checkpoint.txt" resealed)
if(NOT sealed STREQUAL resealed)
    message(FATAL_ERROR "Resuming the amended plan changed its checkpoint")
endif()
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/stale"
    --resume "${ROOT}/amended/checkpoint.txt"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "different plan" OR EXISTS "${ROOT}/stale")
    message(FATAL_ERROR "Amended checkpoint was accepted under the superseded plan")
endif()

# Amending requires a checkpoint of completed phases.
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/no-resume" --amend "${REVISED}"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 2 OR NOT failure MATCHES "--amend requires --resume" OR EXISTS "${ROOT}/no-resume")
    message(FATAL_ERROR "Amendment without a checkpoint was not rejected")
endif()

# A checkpoint only continues under the plan that issued it.
execute_process(COMMAND "${PROGRAM}" "${REVISED}" --output "${ROOT}/wrong-base"
    --resume "${ROOT}/partial/checkpoint.txt"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "different plan" OR EXISTS "${ROOT}/wrong-base")
    message(FATAL_ERROR "Checkpoint was accepted under a foreign plan")
endif()

# Rewriting a completed phase is refused and publishes nothing.
file(READ "${CASE}" plan_text)
string(REPLACE "phase ramp 8000" "phase ramp 8001" sneak "${plan_text}")
if(sneak STREQUAL plan_text)
    message(FATAL_ERROR "Could not build the tampered plan")
endif()
file(WRITE "${ROOT}/sneak.plan" "${sneak}")
execute_process(COMMAND "${PROGRAM}" "${CASE}" --output "${ROOT}/sneak-out"
    --resume "${ROOT}/partial/checkpoint.txt" --amend "${ROOT}/sneak.plan"
    RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE failure)
if(NOT code EQUAL 1 OR NOT failure MATCHES "rewrites completed phase ramp" OR EXISTS "${ROOT}/sneak-out")
    message(FATAL_ERROR "A rewrite of a completed phase was not rejected: ${failure}")
endif()
