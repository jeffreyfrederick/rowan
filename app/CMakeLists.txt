# The date this tree was configured; release builds configure fresh.
string(TIMESTAMP ROWAN_BUILD_DATE "%Y-%m-%d" UTC)
configure_file(Version.h.in "${CMAKE_CURRENT_BINARY_DIR}/Version.h" @ONLY)

# Everything but main(), so the dev demo and tests can drive the real windows.
qt_add_library(rowan_ui STATIC
    ActionRegistry.cpp
    ActionRegistry.h
    AppController.cpp
    SingleInstance.cpp
    SingleInstance.h
    AppController.h
    AppIcon.h
    CommandPalette.cpp
    CommandPalette.h
    Completer.cpp
    Completer.h
    CommandPalette.h
    ConnectionSecurity.cpp
    ConnectionSecurity.h
    ConnectionSheet.cpp
    CalendarView.cpp
    AppendedResults.cpp
    AppendedResults.h
    MenuChip.h
    ColumnsModel.cpp
    FindBar.cpp
    VimMode.cpp
    VimMode.h
    FindBar.h
    DraftModels.cpp
    ItemOverview.cpp
    ItemOverview.h
    DraftModels.h
    ColumnsModel.h
    CalendarView.h
    FilterBar.cpp
    ForeignKeySheet.cpp
    ForeignKeySheet.h
    QuickLook.cpp
    QuickLook.h
    RowDetail.cpp
    RowDetail.h
    FilterBar.h
    FilterOptions.cpp
    FilterOptions.h
    GeneralOptions.cpp
    GeneralOptions.h
    TagsSheet.cpp
    TagsSheet.h
    ResultSearch.cpp
    ResultSearch.h
    ToolbarLayout.cpp
    ToolbarLayout.h
    CustomizeToolbar.cpp
    CustomizeToolbar.h
    ConnectionSheet.h
    HostKeyPrompt.cpp
    HostKeyPrompt.h
    ConnectionTags.cpp
    ConnectionTags.h
    ConsoleLog.cpp
    ConsoleLog.h
    Durations.h
    ErrorBanner.cpp
    ErrorBanner.h
    GridClipboard.cpp
    GridClipboard.h
    GridDelegate.cpp
    GridDelegate.h
    Inspector.cpp
    Inspector.h
    DatabaseSheet.cpp
    DatabaseSheet.h
    FloatingPanel.cpp
    FloatingPanel.h
    DatabaseStack.cpp
    DatabaseStack.h
    MainWindow.cpp
    MainWindow.h
    PasswordSource.cpp
    PasswordSource.h
    PinnedColumns.cpp
    PinnedColumns.h
    SafetyOptions.cpp
    SafetyOptions.h
    QueriesModel.cpp
    QueriesModel.h
    QuerySheets.cpp
    QuerySheets.h
    QueryTab.cpp
    QueryTab.h
    QueryView.cpp
    QueryView.h
    ResultChart.cpp
    ResultChart.h
    ResultModel.cpp
    CodePreview.cpp
    CodePreview.h
    PasscodeLock.cpp
    PasscodeLock.h
    ProcessList.cpp
    ProcessList.h
    UserManagement.cpp
    UserManagement.h
    DatabaseSearch.cpp
    DatabaseSearch.h
    DiagramView.cpp
    DiagramView.h
    BackupWindow.cpp
    BackupWindow.h
    ImportSheet.cpp
    ImportSheet.h
    ExportSheet.cpp
    ExportSheet.h
    Jobs.cpp
    Jobs.h
    MetricsBoard.cpp
    MetricsBoard.h
    Notifications.cpp
    Notifications.h
    ResultModel.h
    SettingsSurface.cpp
    SettingsSurface.h
    SqlEditor.cpp
    SqlViewer.cpp
    SqlViewer.h
    SqlEditor.h
    StatusPill.cpp
    StatusPill.h
    StructureView.cpp
    StructureView.h
    TableGridModel.cpp
    TableBar.cpp
    TableBar.h
    TagStrip.cpp
    TagStrip.h
    TableGridModel.h
    WelcomeWindow.cpp
    WelcomeWindow.h
    Workspace.cpp
    Workspace.h
    WorkspaceSidebar.cpp
    WorkspaceSidebar.h
)
target_include_directories(rowan_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(rowan_ui PUBLIC uikit rowan_core PRIVATE ksyntax rowan_pg Qt6::Concurrent Qt6::Network Qt6::Pdf Qt6::PdfWidgets)

# The library scans this exact resource path for definitions and themes.
qt_add_resources(rowan_ui "highlighting"
    PREFIX "/org.kde.syntax-highlighting"
    BASE resources/highlighting
    FILES
        resources/highlighting/syntax-addons/postgresql.xml
        resources/highlighting/themes/rowan-dark.theme
        resources/highlighting/themes/rowan-light.theme
)

# The app icon, at every size Qt might draw it.
qt_add_resources(rowan_ui "appicon"
    PREFIX "/rowan"
    BASE resources
    FILES
        resources/icons/rowan-16.png
        resources/icons/rowan-24.png
        resources/icons/rowan-32.png
        resources/icons/rowan-48.png
        resources/icons/rowan-64.png
        resources/icons/rowan-128.png
        resources/icons/rowan-256.png
        resources/icons/rowan-512.png
)
# Workspace.cpp has more sections than an object file holds by default.
if(MSVC)
    target_compile_options(rowan_ui PRIVATE /bigobj)
endif()

qt_add_executable(rowan WIN32 main.cpp)
if(WIN32)
    target_sources(rowan PRIVATE rowan.rc)  # the .exe's own icon, from resources/icons/rowan.ico
endif()
target_link_libraries(rowan PRIVATE rowan_ui rowan_pg)
# About links to the notices, so they sit next to the app. Shipped as .txt, which
# every Windows opens; the repo keeps them as Markdown.
add_custom_command(TARGET rowan POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
            "$<TARGET_FILE_DIR:rowan>/THIRD_PARTY_NOTICES.txt")
# The full license texts, next to the app in licenses\: Rowan's own two, the LGPL v3 and
# the GPL v3 it builds on (for Qt), Apache 2.0 (OpenSSL, Abseil), the fonts' OFL and the
# CA bundle's MPL 2.0.
set(_licenses "$<TARGET_FILE_DIR:rowan>/licenses")
add_custom_command(TARGET rowan POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_licenses}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/LICENSE-MIT" "${_licenses}/Rowan-MIT.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/LICENSE-APACHE" "${_licenses}/Apache-2.0.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/third_party/qt/LGPL-3.0.txt" "${_licenses}/LGPL-3.0.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/third_party/qt/GPL-3.0.txt" "${_licenses}/GPL-3.0.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/ui-kit/resources/fonts/inter/OFL.txt" "${_licenses}/OFL-1.1-Inter.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/ui-kit/resources/fonts/jetbrains-mono/OFL.txt" "${_licenses}/OFL-1.1-JetBrainsMono.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/third_party/cacert/LICENSE" "${_licenses}/MPL-2.0.txt"
    VERBATIM)

# Runs from the build tree on double-click, without Qt on PATH.
if(WIN32)
    find_program(WINDEPLOYQT_EXECUTABLE NAMES windeployqt HINTS "${Qt6_DIR}/../../../bin")
    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET rowan POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                    "$<IF:$<CONFIG:Debug>,--debug,--release>"
                    --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler
                    "$<TARGET_FILE:rowan>"
            COMMENT "Deploying Qt runtime next to rowan.exe"
            VERBATIM)
    endif()
endif()
