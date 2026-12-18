include(FetchContent)

# Only the MIT library code is compiled. Upstream's language files carry mixed
# licenses, some GPL, so none are used; Rowan ships its own definition and themes.
FetchContent_Declare(ksyntaxhighlighting
    URL https://github.com/KDE/syntax-highlighting/archive/refs/tags/v6.15.0.tar.gz
    URL_HASH SHA256=73785d9898d38f63eb875c49aaed4638e2173f52a76bfd18b27bad67f3e91db0
    SOURCE_SUBDIR do-not-configure
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(ksyntaxhighlighting)

set(_ksh "${ksyntaxhighlighting_SOURCE_DIR}/src/lib")
qt_add_library(ksyntax STATIC
    "${_ksh}/abstracthighlighter.cpp"
    "${_ksh}/ansihighlighter.cpp"
    "${_ksh}/context.cpp"
    "${_ksh}/contextswitch.cpp"
    "${_ksh}/definition.cpp"
    "${_ksh}/foldingregion.cpp"
    "${_ksh}/format.cpp"
    "${_ksh}/highlightingdata.cpp"
    "${_ksh}/htmlhighlighter.cpp"
    "${_ksh}/keywordlist.cpp"
    "${_ksh}/repository.cpp"
    "${_ksh}/rule.cpp"
    "${_ksh}/state.cpp"
    "${_ksh}/syntaxhighlighter.cpp"
    "${_ksh}/theme.cpp"
    "${_ksh}/themedata.cpp"
    "${_ksh}/wildcardmatcher.cpp"
    "${_ksh}/worddelimiters.cpp"
    ksyntax/logging.cpp
)
target_include_directories(ksyntax PUBLIC "${_ksh}" ksyntax)
target_link_libraries(ksyntax PUBLIC Qt6::Core Qt6::Gui)
target_compile_definitions(ksyntax PRIVATE NO_STANDARD_PATHS QT_USE_QSTRINGBUILDER)
