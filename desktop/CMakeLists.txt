cmake_minimum_required(VERSION 3.16)
project(glove_workbench LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets SerialPort Bluetooth Network DBus)

# Приём данных, расчёт и системный ввод отделены от виджетов окна.
add_library(glove-core src/bindings.cpp src/settings.cpp src/glove.cpp src/mouse.cpp src/wireless_link.cpp src/lan_link.cpp src/pairing_agent.cpp src/wifi_client.cpp)
qt_add_resources(glove-core "gesture_defaults" PREFIX "/" FILES gestures.json)
target_include_directories(glove-core PUBLIC src)
target_link_libraries(glove-core PUBLIC Qt6::Gui Qt6::SerialPort Qt6::Bluetooth Qt6::Network Qt6::DBus)
target_compile_options(glove-core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(glove-workbench src/main.cpp src/application.cpp)
target_link_libraries(glove-workbench PRIVATE glove-core Qt6::Widgets)
target_compile_options(glove-workbench PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)

    add_executable(workbench-tests tests/workbench_tests.cpp)
    target_link_libraries(workbench-tests PRIVATE glove-core Qt6::Test Qt6::Widgets util)
    add_test(NAME workbench COMMAND workbench-tests)
    set_tests_properties(workbench PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(workbench-ui-tests tests/ui_tests.cpp src/application.cpp)
    target_link_libraries(workbench-ui-tests PRIVATE glove-core Qt6::Test Qt6::Widgets util)
    add_test(NAME workbench-ui COMMAND workbench-ui-tests)
    set_tests_properties(workbench-ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Изолированный /dev позволяет проверить ошибку uinput без настоящей мыши.
    find_program(BWRAP bwrap)
    if(BWRAP)
        add_executable(workbench-uinput-error tests/uinput_error.cpp src/application.cpp)
        target_link_libraries(workbench-uinput-error PRIVATE glove-core Qt6::Widgets)
        add_test(NAME workbench-uinput-error COMMAND ${BWRAP} --ro-bind / / --dev /dev
            --unshare-user --unshare-pid --die-with-parent $<TARGET_FILE:workbench-uinput-error>)
        set_tests_properties(workbench-uinput-error PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
