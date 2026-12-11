# QtTest suites. Run with:  ctest --output-on-failure   (headless: QT_QPA_PLATFORM=offscreen is set)
set(MVISTA_TEST_PYTHON_DIR ${CMAKE_SOURCE_DIR}/tests/python)
set(MVISTA_BACKEND_SRC_DIR ${CMAKE_SOURCE_DIR}/Raspberry_Pi)

function(mvista_add_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE mvista_core Qt6::Test)
    target_compile_definitions(${name} PRIVATE
        MVISTA_TEST_PYTHON_DIR="${MVISTA_TEST_PYTHON_DIR}"
        MVISTA_BACKEND_SRC_DIR="${MVISTA_BACKEND_SRC_DIR}"
        MVISTA_TEST_PYTHON="${MVISTA_PYTHON_EXECUTABLE}")
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
endfunction()

mvista_add_test(tst_model_mapping)        # Test C: conversions, gear P/R/N/1-6, telltales, warnings, blink
mvista_add_test(tst_json_parser)          # Test B: telemetry/status parsing, invalid JSON, validation
mvista_add_test(tst_source_exclusivity)   # Test D: hardware vs demo ownership of the model
mvista_add_test(tst_backend_process)      # Test A+E (mock link): QProcess lifecycle, commands, crash/restart, disconnect
mvista_add_test(tst_ble_navigation)   # BLE status + phone navigation IPC -> SpiBackend -> model
