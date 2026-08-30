cmake_minimum_required(VERSION 3.16)
project(PythonScriptQt
    DESCRIPTION "Independent Qt port of the Notepad++ PythonScript plugin by Jiang Liwei"
    HOMEPAGE_URL "https://github.com/1193561652/PythonScript/tree/qt-port"
    LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Widgets)
find_package(Python3 REQUIRED COMPONENTS Interpreter Development)
add_library(PythonScriptQt MODULE
    qt/PythonScriptQt.cpp
    qt/EmbeddedPythonEngine.cpp
    qt/EmbeddedPythonEngine.h
    qt/GeneratedScintillaApi.h
    qt/PluginInterface.h)
target_compile_definitions(PythonScriptQt PRIVATE NPP_PLUGIN_BUILD)
target_link_libraries(PythonScriptQt PRIVATE
    Python3::Python
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Widgets)
set_target_properties(PythonScriptQt PROPERTIES PREFIX "" OUTPUT_NAME "PythonScript-qt")
enable_testing()
add_executable(pythonscript-qt-abi-smoke qt/AbiSmokeTests.cpp qt/PluginInterface.h)
target_compile_definitions(pythonscript-qt-abi-smoke PRIVATE PYTHONSCRIPT_PLUGIN_PATH="$<TARGET_FILE:PythonScriptQt>")
target_link_libraries(pythonscript-qt-abi-smoke PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Widgets)
add_dependencies(pythonscript-qt-abi-smoke PythonScriptQt)
add_test(NAME pythonscript-qt-abi-smoke COMMAND pythonscript-qt-abi-smoke)
add_test(NAME pythonscript-qt-generated-api
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/qt/generate_scintilla_api.py
        --check ${CMAKE_CURRENT_SOURCE_DIR}/PythonScript/src/Scintilla.iface
        ${CMAKE_CURRENT_SOURCE_DIR}/qt/GeneratedScintillaApi.h)
get_target_property(QT_QMAKE_EXECUTABLE Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
get_filename_component(QT_RUNTIME_DIR "${QT_QMAKE_EXECUTABLE}" DIRECTORY)
if(WIN32)
    string(REPLACE ";" "\\;" NPP_TEST_PATH "$ENV{PATH}")
    set_tests_properties(pythonscript-qt-abi-smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${QT_RUNTIME_DIR}\\;${NPP_TEST_PATH}")
else()
    set_tests_properties(pythonscript-qt-abi-smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
install(TARGETS PythonScriptQt LIBRARY DESTINATION . RUNTIME DESTINATION .)
