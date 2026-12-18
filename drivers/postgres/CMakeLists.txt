find_package(PostgreSQL REQUIRED)

qt_add_library(rowan_pg STATIC
    PgDdl.cpp
    PgDdl.h
    PgDriver.cpp
    PgDriver.h
    PgSql.cpp
    PgSql.h
)
target_include_directories(rowan_pg PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rowan_pg PUBLIC rowan_core PRIVATE PostgreSQL::PostgreSQL)
if(WIN32)
    target_link_libraries(rowan_pg PRIVATE crypt32)
endif()

# Mozilla's root bundle, as curl ships it. Merged with the Windows roots for the verify modes.
qt_add_resources(rowan_pg "pg_certs"
    PREFIX "/rowan/certs"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/cacert"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/cacert/cacert.pem"
)
