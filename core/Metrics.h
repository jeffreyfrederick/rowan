#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QStringList>

// The Metrics Board: a canvas of objects that show query results, move
// data, or feed values to other objects through links. Pure, so it tests alone.
namespace rowan::metrics {

enum class Kind { Table, Score, Bar, Line, Pie, Exporter, Importer, Input, Dropdown, Button, Connection };
enum class Refresh { Interval, OnEvent, Manual };
// When a control sends its value: Submit on Enter, End Editing, Value Change, or Event.
enum class Submit { Enter, EndEditing, Change, Event };

QString kindName(Kind kind);  // "Bar chart", for menus and new labels
bool showsData(Kind kind);    // runs a query and shows its result
bool isControl(Kind kind);    // sends a value or an event along its links

struct Object {
    QString id;
    Kind kind = Kind::Table;
    QRect rect;  // on the canvas
    QString label;
    QString sql;
    // What of the result it shows: a chart's x and y, a pie's label and value
    // (x and the first y), a scoreboard's score and detail.
    QString x;
    QStringList y;
    QString score, detail;
    Refresh refresh = Refresh::Manual;
    int interval = 60;  // seconds, for Refresh::Interval
    // A control's variable, how it submits, and whether its value goes in as SQL text.
    QString name;
    Submit submit = Submit::Enter;
    bool asSqlText = false;
    QString value;          // what it holds now
    QStringList choices;    // a dropdown's fixed list; empty with sql set loads them
    // A Connection object's.
    QString profileId;
    QString database;
    // Exporter: csv, json or excel; Importer: csv, json or sql, into table.
    QString format;
    QString table;  // schema.name
};

struct Link {
    QString from;  // a control or a Connection object
    QString to;
    bool operator==(const Link&) const = default;
};

struct Board {
    QString id;
    QString name;
    QList<Object> objects;
    QList<Link> links;
    bool locked = false;
    bool grid = true;
    const Object* find(const QString& id) const;
    Object* find(const QString& id);
    // What sends to an object: its controls, and a Connection object, if any.
    QList<const Object*> sources(const QString& id) const;
    QList<const Object*> targets(const QString& id) const;
};

constexpr int kGrid = 8;  // canvas snap, on the 4 px grid's double
QRect snapped(const QRect& rect);
// The least an object of this kind shrinks to, so its title and content stay usable.
QSize leastSizeFor(Kind kind);
// Snapped, and never smaller than the kind allows.
QRect snapped(const QRect& rect, Kind kind);
// A new object of a kind at a spot: a fitting size, a label, and for controls a name.
Object make(Kind kind, const QPoint& at, const Board& board);
// Refresh intervals, in seconds: 1 second to 30 minutes.
QList<int> intervals();
QString intervalName(int seconds);

QJsonObject toJson(const Board& board);
Board fromJson(const QJsonObject& json);
QJsonObject toJson(const QList<Board>& boards);   // the boards file
QList<Board> boardsFromJson(const QJsonObject& json);

// A query with its variables filled in: $name or '$name'.
// A value goes in bound, as $1, so it can only ever be a value; one inside a string
// is escaped for it. A control set to insert SQL text goes in as written,
// for things like ORDER BY $column.
struct Value {
    QString text;
    bool asSqlText = false;
};
struct Prepared {
    QString sql;
    QList<QString> params;
    QStringList missing;  // variables no linked control gives
};
Prepared prepare(const QString& sql, const QHash<QString, Value>& values);

}  // namespace rowan::metrics
