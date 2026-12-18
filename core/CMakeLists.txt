include(FetchContent)

# Built from source against the installed Qt; the vcpkg port brings its own Qt.
set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(qtkeychain
    URL https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/0.17.0.tar.gz
    URL_HASH SHA256=3b85c3929034b0a99da777130c34d99f006fcd3a9d56564159399a33fee0e504
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(qtkeychain)
set(BUILD_TESTING ON)

qt_add_library(rowan_core STATIC
    ChangeSet.cpp
    ChangeSet.h
    ChartSpec.cpp
    ChartSpec.h
    ConnectionFile.cpp
    ConnectionFile.h
    ConnectionUrl.cpp
    ConnectionUrl.h
    Completion.cpp
    Completion.h
    Export.cpp
    Export.h
    Fuzzy.cpp
    Fuzzy.h
    IDriver.h
    QueryLibrary.cpp
    ScriptLog.cpp
    ScriptLog.h
    Storage.cpp
    Storage.h
    QueryLibrary.h
    QueryParams.cpp
    QueryParams.h
    ProfileStore.cpp
    LocalStore.cpp
    LocalStore.h
    ProfileStore.h
    SchemaChange.cpp
    SchemaChange.h
    Diagram.cpp
    Metrics.cpp
    Metrics.h
    Diagram.h
    Pbkdf2.cpp
    Pbkdf2.h
    Roles.cpp
    Roles.h
    SecretStore.cpp
    ServerTools.cpp
    ServerTools.h
    SecretStore.h
    Security.cpp
    Security.h
    Session.cpp
    Session.h
    SessionDefaults.cpp
    SessionDefaults.h
    SqlFormat.cpp
    SqlFormat.h
    SqlScript.cpp
    StatementLog.cpp
    StatementLog.h
    SqlScript.h
    TableFilter.cpp
    TableFilter.h
    Types.h
    tools/Backup.cpp
    tools/Compress.cpp
    tools/Compress.h
    tools/ExportJob.cpp
    tools/ExportJob.h
    tools/Xlsx.cpp
    tools/Xlsx.h
    tools/Encoding.cpp
    tools/Encoding.h
    tools/Import.cpp
    tools/Import.h
    tools/Backup.h
    tunnel/SshTunnel.cpp
    tunnel/SshTunnel.h
)
target_include_directories(rowan_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${qtkeychain_BINARY_DIR}" "${qtkeychain_SOURCE_DIR}")
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(libssh2 CONFIG REQUIRED)
find_package(RapidJSON CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
target_link_libraries(rowan_core PUBLIC Qt6::Core PRIVATE qt6keychain unofficial::sqlite3::sqlite3 OpenSSL::Crypto libssh2::libssh2)
target_link_libraries(rowan_core PRIVATE rapidjson ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(rowan_core PRIVATE ws2_32)
    # ICU as built into Windows 10 and 11: text encodings for imports.
    target_link_libraries(rowan_core PRIVATE icu)
endif()
