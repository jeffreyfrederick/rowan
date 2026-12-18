# Shared UI shell: frameless window, chrome, Theme and restyled controls.
qt_add_library(uikit STATIC
    include/uikit/Breadcrumb.h
    include/uikit/ColorSwatches.h
    include/uikit/EdgeFade.h
    include/uikit/EdgeGrip.h
    include/uikit/GridHeader.h
    include/uikit/EmptyState.h
    include/uikit/FramelessWindow.h
    include/uikit/IconButton.h
    include/uikit/JoinedButtons.h
    include/uikit/Motion.h
    include/uikit/NativeWindow.h
    include/uikit/Icons.h
    include/uikit/SearchField.h
    include/uikit/SegmentedControl.h
    include/uikit/Spinner.h
    include/uikit/Sidebar.h
    include/uikit/SlidePanel.h
    include/uikit/StatusBar.h
    include/uikit/Style.h
    include/uikit/Switch.h
    include/uikit/Theme.h
    include/uikit/TitleBar.h
    include/uikit/WindowDots.h
    src/Accessible.cpp
    src/Accessible.h
    src/Breadcrumb.cpp
    src/ColorSwatches.cpp
    src/EdgeFade.cpp
    src/EdgeGrip.cpp
    src/GridHeader.cpp
    src/EmptyState.cpp
    src/FramelessWindow.cpp
    src/IconButton.cpp
    src/JoinedButtons.cpp
    src/Motion.cpp
    src/Icons.cpp
    src/NativeFrame.h
    src/SearchField.cpp
    src/SegmentedControl.cpp
    src/Spinner.cpp
    src/Sidebar.cpp
    src/SlidePanel.cpp
    src/StatusBar.cpp
    src/Style.cpp
    src/Switch.cpp
    src/Theme.cpp
    src/TitleBar.cpp
    src/WindowDots.cpp
)

if(WIN32)
    target_sources(uikit PRIVATE src/NativeFrame_win.cpp)
    target_link_libraries(uikit PRIVATE dwmapi shell32 user32)
else()
    target_sources(uikit PRIVATE src/NativeFrame_stub.cpp)
endif()

target_include_directories(uikit PUBLIC include)
target_link_libraries(uikit PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)

file(GLOB _icons RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS resources/icons/*.svg)
qt_add_resources(uikit "uikit_assets"
    PREFIX "/uikit"
    BASE resources
    FILES
        resources/fonts/inter/Inter-Regular.ttf
        resources/fonts/inter/Inter-Medium.ttf
        resources/fonts/inter/Inter-SemiBold.ttf
        resources/fonts/jetbrains-mono/JetBrainsMono-Regular.ttf
        resources/fonts/jetbrains-mono/JetBrainsMono-Italic.ttf
        ${_icons}
)

# Dev-only control gallery, never shipped.
qt_add_executable(uikit-gallery WIN32 gallery/main.cpp)
target_link_libraries(uikit-gallery PRIVATE uikit)
