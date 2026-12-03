
cmake_minimum_required(VERSION 3.20)

project(FootballLeagueSystem
    VERSION 1.0
    LANGUAGES C
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(CURL REQUIRED)
find_package(PkgConfig REQUIRED)

pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)

enable_testing()

# Main application
add_executable(football_system
    src/main.c
    src/app.c
    src/cli.c
    src/csv_reader.c
    src/historical_data.c
    src/player_match.c
    src/dataset.c
    src/match_display.c
    src/match_query.c
    src/api_client.c
    src/match_parser.c
    src/match_service.c
    src/standings.c
    src/match_validation.c
    src/match_storage.c
)

target_include_directories(football_system
    PRIVATE include
)

target_link_libraries(football_system
    PRIVATE
    CURL::libcurl
    PkgConfig::CJSON
)

add_executable(test_app
    tests/tests/test_app.c
    src/app.c
    src/cli.c
    src/csv_reader.c
    src/historical_data.c
    src/dataset.c
    src/match_query.c
    src/match_display.c
    src/standings.c
    src/match_storage.c
    src/match_validation.c
)

target_include_directories(test_app PRIVATE include)

add_test(NAME app COMMAND test_app)

add_test(
    NAME import_history_cli
    COMMAND ${CMAKE_COMMAND}
        "-DPROGRAM=$<TARGET_FILE:football_system>"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/import_history_cli"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_import_history.cmake"
)

add_executable(test_csv_reader tests/test_csv_reader.c src/csv_reader.c)
target_include_directories(test_csv_reader PRIVATE include tests)
add_test(NAME csv_reader COMMAND test_csv_reader)

add_executable(test_historical
    tests/test_historical.c
    src/historical_data.c
    src/player_match.c
    src/csv_reader.c
)
target_include_directories(test_historical PRIVATE include tests)
add_test(NAME historical
    COMMAND test_historical ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard
)

add_executable(test_team_event
    tests/test_team_event.c
    src/team_match.c
    src/match_event.c
    src/historical_data.c
    src/csv_reader.c
)
target_include_directories(test_team_event PRIVATE include tests)
add_test(NAME team_event
    COMMAND test_team_event ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard
)

add_executable(test_dataset tests/test_dataset.c src/dataset.c src/match_query.c
               src/match_storage.c src/match_validation.c)
target_include_directories(test_dataset PRIVATE include tests)
add_test(NAME dataset COMMAND test_dataset)

# Separate storage test
add_executable(storage_test
    src/storage_test.c
    src/match_storage.c
    src/match_validation.c
)

target_include_directories(storage_test PRIVATE include)
add_test(NAME storage_smoke COMMAND storage_test)
set_tests_properties(storage_smoke PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(test_storage
    tests/tests/test_storage.c
    src/match_storage.c
    src/match_validation.c
)

target_include_directories(test_storage PRIVATE include)

add_test(NAME storage
    COMMAND test_storage ${CMAKE_SOURCE_DIR}/data/matches_epl_2026.csv
)

add_executable(test_validation
    tests/tests/test_validation.c
    src/match_validation.c
)

target_include_directories(test_validation PRIVATE include)

add_test(NAME validation COMMAND test_validation)

add_executable(test_standings
    tests/tests/test_standings.c
    src/standings.c
    src/match_storage.c
    src/match_validation.c
)

target_include_directories(test_standings PRIVATE include)

add_test(NAME standings
    COMMAND test_standings ${CMAKE_SOURCE_DIR}/data/matches_epl_2026.csv
)

# Separate HTTP test
add_executable(api_test
    src/api_test.c
)

target_link_libraries(api_test
    PRIVATE CURL::libcurl
)
add_test(NAME api COMMAND api_test)
add_executable(test_query
    tests/tests/test_query.c
    src/match_query.c
    src/standings.c
)
target_include_directories(test_query PRIVATE include tests)
add_test(NAME query COMMAND test_query)

add_executable(test_service tests/test_service.c src/match_service.c)
target_include_directories(test_service PRIVATE include tests)
target_compile_definitions(test_service PRIVATE RETRY_DELAY_MS=0)
add_test(NAME service COMMAND test_service)

add_executable(test_features tests/tests/test_features.c src/feature_builder.c src/historical_data.c src/csv_reader.c)
target_include_directories(test_features PRIVATE include tests)
target_link_libraries(test_features PRIVATE m)
add_test(NAME features COMMAND test_features ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard)

add_executable(feature_tool src/feature_tool.c src/feature_builder.c src/historical_data.c src/csv_reader.c)
target_include_directories(feature_tool PRIVATE include)
target_link_libraries(feature_tool PRIVATE m)

# Version 2 feature engineering
add_executable(feature_tool_v2
    src/feature_tool_v2.c
    src/feature_builder_v2.c
    src/market_features.c
    src/feature_builder.c
    src/historical_data.c
    src/csv_reader.c
)
target_include_directories(feature_tool_v2 PRIVATE include)
target_link_libraries(feature_tool_v2 PRIVATE m)

add_executable(test_features_v2
    tests/tests/test_features_v2.c
    src/feature_builder_v2.c
    src/market_features.c
    src/feature_builder.c
    src/historical_data.c
    src/csv_reader.c
)
target_include_directories(test_features_v2 PRIVATE include tests)
target_link_libraries(test_features_v2 PRIVATE m)
add_test(NAME features_v2
    COMMAND test_features_v2 ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard
)

set(ML_SOURCES src/ml_dataset.c src/logreg.c src/ml_metrics.c src/ml_baseline.c src/ml_model.c src/ml_pipeline.c
               src/feature_builder.c src/historical_data.c src/csv_reader.c)

add_executable(test_ml tests/tests/test_ml.c ${ML_SOURCES})
target_include_directories(test_ml PRIVATE include tests)
target_link_libraries(test_ml PRIVATE m)
add_test(NAME ml COMMAND test_ml ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard)

add_executable(train_tool src/train_tool.c ${ML_SOURCES})
target_include_directories(train_tool PRIVATE include)
target_link_libraries(train_tool PRIVATE m)

add_executable(draw_investigation_tool src/draw_investigation_tool.c ${ML_SOURCES})
target_include_directories(draw_investigation_tool PRIVATE include)
target_link_libraries(draw_investigation_tool PRIVATE m)

set(ML2_SOURCES
    src/logreg.c
    src/ml_metrics.c
    src/ml2_dataset.c
    src/ml2_model.c
    src/ml2_metrics.c
    src/ml2_pipeline.c
    src/feature_builder.c
    src/feature_builder_v2.c
    src/market_features.c
    src/historical_data.c
    src/csv_reader.c
)

add_executable(test_ml2 tests/tests/test_ml2.c ${ML_SOURCES} ${ML2_SOURCES})
target_include_directories(test_ml2 PRIVATE include tests)
target_link_libraries(test_ml2 PRIVATE m)
add_test(NAME ml2
    COMMAND test_ml2 ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard
)

# --- Version 2 standalone training tool -------------------------------------
add_executable(train_tool_v2 src/train_tool_v2.c ${ML2_SOURCES})
target_include_directories(train_tool_v2 PRIVATE include)
target_link_libraries(train_tool_v2 PRIVATE m)

# Stage 3 ablation: no model files are written, so ml2_model.c is not linked.
set(ABL_SOURCES
    src/ablation.c
    ${ML2_SOURCES}
)
list(REMOVE_ITEM ABL_SOURCES src/ml2_model.c)

add_executable(ablation_tool src/ablation_tool.c ${ABL_SOURCES})
target_include_directories(ablation_tool PRIVATE include)
target_link_libraries(ablation_tool PRIVATE m)

add_executable(test_ablation tests/tests/test_ablation.c ${ABL_SOURCES})
target_include_directories(test_ablation PRIVATE include tests)
target_link_libraries(test_ablation PRIVATE m)
add_test(NAME ablation
    COMMAND test_ablation ${CMAKE_SOURCE_DIR}/data/external/pl_history_dashboard
)

# Stage 4 rolling-origin comparison: no model files are written, so ml2_model.c is not linked.
set(S4_SOURCES
    src/stage4.c
    ${ML2_SOURCES}
)
list(REMOVE_ITEM S4_SOURCES src/ml2_model.c)

add_executable(stage4_tool src/stage4_tool.c ${S4_SOURCES})
target_include_directories(stage4_tool PRIVATE include)
target_link_libraries(stage4_tool PRIVATE m)

add_executable(test_stage4 tests/tests/test_stage4.c ${S4_SOURCES})
target_include_directories(test_stage4 PRIVATE include tests)
target_link_libraries(test_stage4 PRIVATE m)
add_test(NAME stage4
    COMMAND test_stage4
)

# Stage 5: frozen C0 model and final-evaluation preparation. The final evaluation is NOT built (S5_FINAL_ENABLED = 0).
# ml2_model.c IS linked here: the frozen model is saved and loaded back.
set(S5_SOURCES
    src/stage5.c
    src/stage4.c
    ${ML2_SOURCES}
)

add_executable(stage5_tool src/stage5_tool.c ${S5_SOURCES})
target_include_directories(stage5_tool PRIVATE include)
target_link_libraries(stage5_tool PRIVATE m)

add_executable(test_stage5 tests/tests/test_stage5.c ${S5_SOURCES})
target_include_directories(test_stage5 PRIVATE include tests)
target_link_libraries(test_stage5 PRIVATE m)
add_test(NAME stage5
    COMMAND test_stage5
)

# Stage 6: the frozen C0 model inside the application (read-only use of the Stage 5 artifacts).
set(PRED_SOURCES
    src/predictor.c
    src/stage5.c
    src/stage4.c
    ${ML2_SOURCES}
)

# football_system already has csv_reader.c, historical_data.c, match_query.c and standings.c
set(APP_PRED_SOURCES src/app_predict.c ${PRED_SOURCES})
list(REMOVE_ITEM APP_PRED_SOURCES src/csv_reader.c src/historical_data.c)
target_sources(football_system PRIVATE ${APP_PRED_SOURCES})
target_link_libraries(football_system PRIVATE m)

# One-shot final evaluation of the frozen C0 (separate from stage5.c; carries its own gate).
set(S5F_SOURCES
    src/stage5_final.c
    ${PRED_SOURCES}
)
add_executable(stage5_final_tool src/stage5_final_tool.c ${S5F_SOURCES})
target_include_directories(stage5_final_tool PRIVATE include)
target_link_libraries(stage5_final_tool PRIVATE m)

add_executable(test_stage5_final tests/tests/test_stage5_final.c src/stage5_final.c ${S5_SOURCES})
target_include_directories(test_stage5_final PRIVATE include tests)
target_link_libraries(test_stage5_final PRIVATE m)
add_test(NAME stage5_final
    COMMAND test_stage5_final
)

add_executable(test_predictor
    tests/tests/test_predictor.c
    src/app_predict.c
    src/app.c
    src/cli.c
    src/dataset.c
    src/match_query.c
    src/match_display.c
    src/standings.c
    src/match_storage.c
    src/match_validation.c
    ${PRED_SOURCES}
)
target_include_directories(test_predictor PRIVATE include tests)
target_link_libraries(test_predictor PRIVATE m)
# synthetic data only: no real data, no frozen model, no match of 2021 or later is opened
add_test(NAME predictor COMMAND test_predictor)

# Stage 7: machine interface for the web interface (read-only; no network code, no changes to Stage 4/5/6 code).
set(API_SOURCES
    src/api_service.c
    src/match_detail.c
    src/json_out.c
    src/dataset.c
    src/match_validation.c
    src/match_storage.c
    src/match_query.c
    src/standings.c
    ${PRED_SOURCES}
)

add_executable(football_api src/api_main.c ${API_SOURCES})
target_include_directories(football_api PRIVATE include)
target_link_libraries(football_api PRIVATE m)

add_executable(make_demo_data tests/tools/make_demo_data.c ${API_SOURCES})
target_include_directories(make_demo_data PRIVATE include tests/tests)
target_link_libraries(make_demo_data PRIVATE m)

add_executable(test_api_service tests/tests/test_api_service.c ${API_SOURCES})
target_include_directories(test_api_service PRIVATE include tests tests/tests)
target_link_libraries(test_api_service PRIVATE m)
# synthetic data only: the test writes its own season files and model into a temporary folder
add_test(NAME api_service COMMAND test_api_service)

# ---------------------------------------------------------------- Stage 7: web interface tests
# These run only when Node.js (>= 20) is installed. They need no npm packages. The browser components
# (vitest, "npm run test:components") are run separately after "npm install" in ui/.
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    set(UI_DIR ${CMAKE_SOURCE_DIR}/ui)
    set(UI_DEMO_DIR ${CMAKE_BINARY_DIR}/ui_demo_data)
    file(GLOB UI_BRIDGE_TESTS ${UI_DIR}/server/test/*.test.js)

    add_test(NAME ui_demo_clean COMMAND ${CMAKE_COMMAND} -E remove_directory ${UI_DEMO_DIR})
    add_test(NAME ui_demo_data COMMAND make_demo_data ${UI_DEMO_DIR})
    set_tests_properties(ui_demo_clean PROPERTIES FIXTURES_SETUP ui_demo_clean)
    set_tests_properties(ui_demo_data PROPERTIES FIXTURES_REQUIRED ui_demo_clean FIXTURES_SETUP ui_demo)

    add_test(NAME ui_logic COMMAND ${NODE_EXECUTABLE} --test web/test/logic.test.mjs WORKING_DIRECTORY ${UI_DIR})
    add_test(NAME ui_bridge COMMAND ${NODE_EXECUTABLE} --test ${UI_BRIDGE_TESTS} WORKING_DIRECTORY ${UI_DIR})
    add_test(NAME ui_render COMMAND ${NODE_EXECUTABLE} --test web/test/render.test.mjs WORKING_DIRECTORY ${UI_DIR})
    set_tests_properties(ui_bridge ui_render PROPERTIES
        FIXTURES_REQUIRED ui_demo
        ENVIRONMENT "FOOTBALL_API_BIN=$<TARGET_FILE:football_api>;FOOTBALL_DEMO_DIR=${UI_DEMO_DIR}")
else()
    message(STATUS "Node.js not found: the web interface tests (ui_*) are not registered")
endif()
