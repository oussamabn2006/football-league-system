if(NOT DEFINED PROGRAM OR NOT DEFINED WORK_DIR)
    message(FATAL_ERROR "PROGRAM and WORK_DIR must be provided")
endif()

file(MAKE_DIRECTORY "${WORK_DIR}/data")

set(source "${WORK_DIR}/matches.csv")
file(WRITE "${source}"
    "match_id,season,date,home,away,home_goals,away_goals,result,ht_home_goals,ht_away_goals,referee,home_shots,away_shots,home_shots_on_target,away_shots_on_target,home_fouls,away_fouls,home_corners,away_corners,home_yellow,away_yellow,home_red,away_red,odds_home,odds_draw,odds_away,attendance,ground\r\n"
    "1992-001,1992-93,1992-08-15,Arsenal,Norwich City,2,1,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n"
    "1993-001,1993-94,1993-08-14,Everton,Arsenal,0,3,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n"
)

set(existing_season "${WORK_DIR}/data/matches_epl_1992.csv")
file(WRITE "${existing_season}" "preserve this existing season file\n")

execute_process(
    COMMAND "${PROGRAM}" --import-history matches.csv
    WORKING_DIRECTORY "${WORK_DIR}"
    RESULT_VARIABLE import_result
    OUTPUT_VARIABLE import_output
    ERROR_VARIABLE import_error
)

if(NOT import_result STREQUAL "0")
    message(FATAL_ERROR
        "--import-history failed with ${import_result}\n"
        "stdout:\n${import_output}\nstderr:\n${import_error}")
endif()

if(NOT import_output MATCHES "Historical import complete: 2 matches across 2 seasons\\.")
    message(FATAL_ERROR "Import completion summary missing:\n${import_output}")
endif()

if(import_output MATCHES "FOOTBALL LEAGUE SYSTEM|Choice:")
    message(FATAL_ERROR "Import fell through to the interactive menu:\n${import_output}")
endif()

file(READ "${existing_season}" existing_contents)
if(NOT existing_contents STREQUAL "preserve this existing season file\n")
    message(FATAL_ERROR "Import overwrote an existing season file")
endif()

if(NOT EXISTS "${WORK_DIR}/data/matches_epl_1993.csv")
    message(FATAL_ERROR "Import did not create the missing season file")
endif()

execute_process(
    COMMAND "${PROGRAM}" --import-history missing.csv
    WORKING_DIRECTORY "${WORK_DIR}"
    RESULT_VARIABLE invalid_result
    OUTPUT_VARIABLE invalid_output
    ERROR_VARIABLE invalid_error
)

if(invalid_result STREQUAL "0")
    message(FATAL_ERROR "Import unexpectedly succeeded for a missing source path")
endif()

if(NOT "${invalid_output}${invalid_error}" MATCHES "Could not read the historical matches")
    message(FATAL_ERROR
        "Missing source did not report the import error\n"
        "stdout:\n${invalid_output}\nstderr:\n${invalid_error}")
endif()

if("${invalid_output}${invalid_error}" MATCHES "FOOTBALL LEAGUE SYSTEM|Choice:")
    message(FATAL_ERROR "Invalid import fell through to the interactive menu")
endif()
