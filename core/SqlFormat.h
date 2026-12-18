#pragma once

#include <QString>

// Lays SQL out one clause per line, with lists broken one item per line and
// subqueries indented. Strings, comments and quoted names come through exactly
// as written. Pure, so it tests alone.
namespace rowan::sqlformat {

enum class KeywordCase { Upper, Lower, Keep };
enum class Commas { Trailing, Leading };
// Indent types. Tabular puts each clause's keywords in a 10-column
// margin, on its left or against its right, with what follows at column 10; it
// ignores indent, as the sql-formatter library does.
enum class Layout { Standard, TabularLeft, TabularRight };
constexpr int kTabularWidth = 10;

struct Options {
    KeywordCase keywords = KeywordCase::Upper;
    Commas commas = Commas::Trailing;
    int indent = 4;
    Layout layout = Layout::Standard;
};

QString format(const QString& sql, const Options& options = {});
// Uglify: one line, single spaces, nothing else changed. A -- comment becomes a
// /* */ one, so it can't swallow the rest of the line.
QString uglify(const QString& sql);

}  // namespace rowan::sqlformat
