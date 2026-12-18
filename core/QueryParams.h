#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// Query parameters: placeholders in the SQL that ask for a
// value before running. Rowan binds the values ($1, $2, ...) instead of pasting
// them into the text, so a value can never change the statement. Pure, so it
// tests alone.
namespace rowan::queryparams {

// Six formats: :id, %id%, ?, ${id}, $id, {{id}}.
enum class Format { Colon, Percent, Question, DollarBraces, Dollar, DoubleBraces };

QString example(Format format);  // ":id" and so on

struct Placeholder {
    QString name;  // "status"; a ? is "?1", "?2", by position
    int start = 0;
    int length = 0;
    bool inString = false;     // inside '...', found only with inStrings
    bool backslashes = false;  // inside E'...', where a backslash escapes
};

// Comments, quoted names and dollar-quoted bodies never hold one; strings only
// with inStrings. A ? is a parameter only where a value can go, so the jsonb
// operators (?, ?| and ?&) stay operators, and in a subscript a colon is an array
// slice's, so arr[1:n] holds no :n, while ARRAY[:a, :b] holds two.
QList<Placeholder> find(const QString& sql, Format format, bool inStrings);
QStringList names(const QList<Placeholder>& found);  // each once, in order

// What the user typed, as the value sent: NULL is a null, '...' loses its quotes
// (with '' as one quote), anything else goes as typed. Postgres reads the text
// as whatever type the place needs.
QString valueOf(const QString& typed);

struct Bound {
    QString sql;           // with $n where each placeholder was
    QList<QString> params; // $1 first; a null QString is NULL
    QString error;         // set when it can't be bound, like a $1 of the statement's own beside them
    // Where the server's error offsets in sql fall in the text as written.
    int toOriginal(int offset) const;

    struct Span {
        int boundStart = 0, boundEnd = 0;
        int start = 0, end = 0;
    };
    QList<Span> spans;
};

// One name is one $n however often it appears. A placeholder inside a string
// can't be bound, so its value goes in escaped for that string instead.
Bound bind(const QString& sql, const QList<Placeholder>& found, const QHash<QString, QString>& typed);

}  // namespace rowan::queryparams
