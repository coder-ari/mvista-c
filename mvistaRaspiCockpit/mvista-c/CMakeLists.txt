cmake_minimum_required(VERSION 3.21)
project(MotorcycleCockpit VERSION 1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Quick)
qt_standard_project_setup()

# Python interpreter used to run the UART backend (override: -DMVISTA_PYTHON_EXECUTABLE=/usr/bin/python3.11,
# or at run time with $MVISTA_PYTHON / --python).
set(MVISTA_PYTHON_EXECUTABLE "python3" CACHE STRING "Python interpreter used for the UART backend")

# Model + simulator + UART backend adapter: one static library shared by the application and the tests.
qt_add_library(mvista_core STATIC
    src/models/MotorcycleDataModel.h src/models/MotorcycleDataModel.cpp
    src/simulation/MotorcycleSimulator.h src/simulation/MotorcycleSimulator.cpp
    src/backend/SpiBackend.h src/backend/SpiBackend.cpp
    src/backend/TelemetrySource.h src/backend/TelemetrySource.cpp
    src/backend/ConsoleCommandReader.h src/backend/ConsoleCommandReader.cpp
)
target_include_directories(mvista_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(mvista_core PUBLIC MVISTA_DEFAULT_PYTHON="${MVISTA_PYTHON_EXECUTABLE}")
target_link_libraries(mvista_core PUBLIC Qt6::Core Qt6::Gui)

qt_add_executable(motorcycle_cockpit
    src/main.cpp
)

# QML singletons (must be flagged before qt_add_qml_module sees the files).
set_source_files_properties(
    qml/theme/Theme.qml
    qml/theme/Icons.qml
    qml/theme/DemoData.qml
    qml/theme/SystemClock.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE
)

# RESOURCE_PREFIX is explicit so the qrc path is identical on Qt 6.4 (Raspberry
# Pi OS Bookworm) and on newer Qt, where /qt/qml is the default.
qt_add_qml_module(motorcycle_cockpit URI MotorcycleCockpit VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    QML_FILES
    qml/Main.qml
    qml/screens/DriveScreen.qml
    qml/screens/PairingScreen.qml
    # theme
    qml/theme/Theme.qml
    qml/theme/Icons.qml
    qml/theme/DemoData.qml
    qml/theme/SystemClock.qml
    # primitives
    qml/components/HmiText.qml
    qml/components/AngularPanel.qml
    qml/components/GlowSpot.qml
    qml/components/BackgroundPattern.qml
    qml/components/VectorIcon.qml
    # instruments
    qml/components/StatusBar.qml
    qml/components/Telltale.qml
    qml/components/TachometerBar.qml
    qml/components/MainInstruments.qml
    qml/components/GaugeRow.qml
    qml/components/FuelGauge.qml
    qml/components/TemperatureGauge.qml
    qml/components/BatteryGauge.qml
    qml/components/Speedometer.qml
    qml/components/GearIndicator.qml
    qml/components/RightTelemetryPanel.qml
    qml/components/NavigationPanel.qml
    # development controls
    qml/controls/SimulationPanel.qml
    RESOURCES
    qml/fonts/ChakraPetch-Medium.ttf
    qml/fonts/ChakraPetch-SemiBold.ttf
    qml/fonts/ChakraPetch-SemiBoldItalic.ttf
    qml/fonts/ChakraPetch-BoldItalic.ttf
    qml/fonts/LICENSE-ChakraPetch-OFL.txt
)
target_link_libraries(motorcycle_cockpit PRIVATE mvista_core Qt6::Quick)

# ---- Python UART backend: copied next to the executable (build/backend/) ------------------------------
set(MVISTA_BACKEND_FILES
    backend_service.py main.py uart_driver.py protocol_handler.py protocol.py packet_decoder.py packet_encoder.py
    vehicle_state.py communication_monitor.py crc32.py ble_protocol.py ble_gatt_server.py requirements.txt)
set(MVISTA_BACKEND_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Raspberry_Pi)
set(MVISTA_BACKEND_OUT_DIR $<TARGET_FILE_DIR:motorcycle_cockpit>/backend)
set(_backend_copy_cmds)
foreach(f IN LISTS MVISTA_BACKEND_FILES)
    if(NOT EXISTS ${MVISTA_BACKEND_SRC_DIR}/${f})
        message(FATAL_ERROR "Missing backend file: ${MVISTA_BACKEND_SRC_DIR}/${f}")
    endif()
    list(APPEND _backend_copy_cmds
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MVISTA_BACKEND_SRC_DIR}/${f} ${MVISTA_BACKEND_OUT_DIR}/${f})
endforeach()
add_custom_target(mvista_backend ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${MVISTA_BACKEND_OUT_DIR}
    ${_backend_copy_cmds}
    COMMENT "Copying Python UART backend to ${MVISTA_BACKEND_OUT_DIR}"
    VERBATIM)
add_dependencies(motorcycle_cockpit mvista_backend)

install(TARGETS motorcycle_cockpit RUNTIME DESTINATION bin)
install(DIRECTORY ${MVISTA_BACKEND_SRC_DIR}/ DESTINATION bin/backend
        FILES_MATCHING PATTERN "*.py" PATTERN "requirements.txt"
        PATTERN "__pycache__" EXCLUDE)

# ---- tests (cmake -DMVISTA_BUILD_TESTS=ON; run: ctest --output-on-failure) --------------------------------
option(MVISTA_BUILD_TESTS "Build the QtTest suites" ON)
if(MVISTA_BUILD_TESTS)
    find_package(Qt6 6.4 QUIET COMPONENTS Test)
    if(Qt6Test_FOUND)
        enable_testing()
        add_subdirectory(tests/cpp)
    else()
        message(STATUS "Qt6Test not found - QtTest suites skipped (apt install qt6-base-dev provides it)")
    endif()
endif()
