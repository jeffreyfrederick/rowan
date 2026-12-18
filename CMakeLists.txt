cmake_minimum_required(VERSION 3.21)

# The one place the app version lives.
project(Rowan VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Allowed modules only (LGPLv3, dynamic). Network keeps one copy running per user.
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Concurrent Network Svg Pdf PdfWidgets)
qt_standard_project_setup(REQUIRES 6.8)

enable_testing()

add_subdirectory(third_party)
add_subdirectory(ui-kit)
add_subdirectory(core)
add_subdirectory(drivers/postgres)
add_subdirectory(app)
add_subdirectory(tests)
