qt_add_executable(uikit_tests uikit_tests.cpp)
if(WIN32)
    target_sources(uikit_tests PRIVATE uikit_native_win.cpp)
endif()
target_link_libraries(uikit_tests PRIVATE uikit)
set_target_properties(uikit_tests PROPERTIES WIN32_EXECUTABLE OFF)

find_package(unofficial-sqlite3 CONFIG REQUIRED)
qt_add_executable(core_tests core_tests.cpp TcpProxy.cpp TcpProxy.h)
find_package(ZLIB REQUIRED)
find_package(PostgreSQL REQUIRED)
target_link_libraries(core_tests PRIVATE rowan_pg unofficial::sqlite3::sqlite3 ZLIB::ZLIB PostgreSQL::PostgreSQL ws2_32)
set_target_properties(core_tests PROPERTIES WIN32_EXECUTABLE OFF)
target_compile_definitions(core_tests PRIVATE ROWAN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME core_tests COMMAND core_tests)

qt_add_executable(grid_tests grid_tests.cpp FakeDriver.h)
target_link_libraries(grid_tests PRIVATE rowan_ui rowan_pg ksyntax Qt6::Pdf Qt6::PdfWidgets)
set_target_properties(grid_tests PROPERTIES WIN32_EXECUTABLE OFF)
# One big file of UI tests: more sections than an object file holds by default.
if(MSVC)
    target_compile_options(grid_tests PRIVATE /bigobj)
endif()
add_test(NAME grid_tests COMMAND grid_tests)

qt_add_executable(rowan-demo WIN32 demo_main.cpp FakeDriver.h)
target_link_libraries(rowan-demo PRIVATE rowan_ui rowan_pg)

cmake_path(CONVERT "${Qt6_DIR}/../../../bin" TO_NATIVE_PATH_LIST _qt_bin NORMALIZE)
add_test(NAME uikit_tests COMMAND uikit_tests)
set_tests_properties(uikit_tests core_tests grid_tests PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORM_PLUGIN_PATH=${_qt_bin}/../plugins/platforms"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
