#include "Metrics.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QSize>

#include <algorithm>
#include <cmath>
#include <QUuid>

#include "QueryParams.h"

namespace rowan::metrics {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("Metrics", text); }

const QStringList& kindKeys() {
    static const QStringList keys{"table", "score", "bar", "line", "pie", "exporter", "importer", "input", "dropdown", "button", "connection"};
    return keys;
}
const QStringList& refreshKeys() {
    static const QStringList keys{"interval", "event", "manual"};
    return keys;
}
const QStringList& submitKeys() {
    static const QStringList keys{"enter", "endEditing", "change", "event"};
    return keys;
}

QSize sizeFor(Kind kind) {
    switch (kind) {
    case Kind::Table: return {480, 280};
    case Kind::Score: return {200, 120};
    case Kind::Bar:
    case Kind::Line:
    case Kind::Pie: return {440, 280};
    case Kind::Input:
    case Kind::Dropdown: return {240, 88};
    case Kind::Button:
    case Kind::Exporter:
    case Kind::Importer:
    case Kind::Connection: return {200, 88};
    }
    return {240, 160};
}

}  // namespace

QString kindName(Kind kind) {
    switch (kind) {
    case Kind::Table: return tr("Data table");
    case Kind::Score: return tr("Scoreboard");
    case Kind::Bar: return tr("Bar chart");
    case Kind::Line: return tr("Line chart");
    case Kind::Pie: return tr("Pie chart");
    case Kind::Exporter: return tr("Exporter");
    case Kind::Importer: return tr("Importer");
    case Kind::Input: return tr("Input field");
    case Kind::Dropdown: return tr("Dropdown");
    case Kind::Button: return tr("Button");
    case Kind::Connection: return tr("Connection");
    }
    return {};
}

bool showsData(Kind kind) {
    return kind == Kind::Table || kind == Kind::Score || kind == Kind::Bar || kind == Kind::Line || kind == Kind::Pie;
}

bool isControl(Kind kind) { return kind == Kind::Input || kind == Kind::Dropdown || kind == Kind::Button; }

const Object* Board::find(const QString& id) const {
    for (const Object& o : objects)
        if (o.id == id) return &o;
    return nullptr;
}

Object* Board::find(const QString& id) {
    for (Object& o : objects)
        if (o.id == id) return &o;
    return nullptr;
}

QList<const Object*> Board::sources(const QString& id) const {
    QList<const Object*> out;
    for (const Link& l : links)
        if (l.to == id)
            if (const Object* o = find(l.from)) out.append(o);
    return out;
}

QList<const Object*> Board::targets(const QString& id) const {
    QList<const Object*> out;
    for (const Link& l : links)
        if (l.from == id)
            if (const Object* o = find(l.to)) out.append(o);
    return out;
}

// Each edge to the grid, so a side that wasn't dragged stays where it was.
QRect snapped(const QRect& r) {
    const auto snap = [](int v) { return int(std::lround(double(v) / kGrid)) * kGrid; };
    const int left = snap(r.x()), top = snap(r.y());
    return {left, top, std::max(kGrid * 8, snap(r.x() + r.width()) - left), std::max(kGrid * 6, snap(r.y() + r.height()) - top)};
}

QSize leastSizeFor(Kind kind) {
    switch (kind) {
    case Kind::Table:
    case Kind::Bar:
    case Kind::Line:
    case Kind::Pie: return {kGrid * 25, kGrid * 16};  // a few rows, or a chart with its axis
    case Kind::Score: return {kGrid * 16, kGrid * 10};  // the figure and its label
    case Kind::Input:
    case Kind::Dropdown: return {kGrid * 20, kGrid * 9};  // the title and one field
    case Kind::Button:
    case Kind::Exporter:
    case Kind::Importer:
    case Kind::Connection: return {kGrid * 16, kGrid * 9};
    }
    return {kGrid * 16, kGrid * 9};
}

QRect snapped(const QRect& rect, Kind kind) {
    QRect r = snapped(rect);
    const QSize least = leastSizeFor(kind);
    r.setWidth(std::max(r.width(), least.width()));
    r.setHeight(std::max(r.height(), least.height()));
    return r;
}

Object make(Kind kind, const QPoint& at, const Board& board) {
    Object o;
    o.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    o.kind = kind;
    o.rect = snapped(QRect(at, sizeFor(kind)), kind);
    // "Bar chart 2" when there's a Bar chart already.
    int n = 1;
    for (const Object& other : board.objects) n += other.kind == kind ? 1 : 0;
    o.label = n > 1 ? QStringLiteral("%1 %2").arg(kindName(kind)).arg(n) : kindName(kind);
    if (kind == Kind::Input) o.name = n > 1 ? QStringLiteral("input%1").arg(n) : QStringLiteral("input");  // the usual default
    if (kind == Kind::Dropdown) {
        o.name = n > 1 ? QStringLiteral("choice%1").arg(n) : QStringLiteral("choice");
        o.submit = Submit::Change;
    }
    if (kind == Kind::Button) o.label = n > 1 ? tr("Run %1").arg(n) : tr("Run");
    if (kind == Kind::Exporter) o.format = QStringLiteral("csv");
    if (kind == Kind::Importer) o.format = QStringLiteral("csv");
    return o;
}

QList<int> intervals() { return {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800}; }

QString intervalName(int seconds) {
    if (seconds < 60) return seconds == 1 ? tr("Every second") : tr("Every %1 seconds").arg(seconds);
    const int minutes = seconds / 60;
    return minutes == 1 ? tr("Every minute") : tr("Every %1 minutes").arg(minutes);
}

QJsonObject toJson(const Board& b) {
    QJsonArray objects;
    for (const Object& o : b.objects) {
        QJsonObject j{{"id", o.id},
                      {"kind", kindKeys().value(int(o.kind))},
                      {"rect", QJsonArray{o.rect.x(), o.rect.y(), o.rect.width(), o.rect.height()}},
                      {"label", o.label}};
        const auto put = [&j](const char* key, const QString& v) {
            if (!v.isEmpty()) j.insert(QLatin1String(key), v);
        };
        put("sql", o.sql);
        put("x", o.x);
        if (!o.y.isEmpty()) j.insert("y", QJsonArray::fromStringList(o.y));
        put("score", o.score);
        put("detail", o.detail);
        j.insert("refresh", refreshKeys().value(int(o.refresh)));
        j.insert("interval", o.interval);
        put("name", o.name);
        if (isControl(o.kind)) j.insert("submit", submitKeys().value(int(o.submit)));
        if (o.asSqlText) j.insert("asSqlText", true);
        put("value", o.value);
        if (!o.choices.isEmpty()) j.insert("choices", QJsonArray::fromStringList(o.choices));
        put("profileId", o.profileId);
        put("database", o.database);
        put("format", o.format);
        put("table", o.table);
        objects.append(j);
    }
    QJsonArray links;
    for (const Link& l : b.links) links.append(QJsonObject{{"from", l.from}, {"to", l.to}});
    return {{"id", b.id}, {"name", b.name}, {"objects", objects}, {"links", links}, {"locked", b.locked}, {"grid", b.grid}};
}

Board fromJson(const QJsonObject& json) {
    Board b;
    b.id = json.value("id").toString();
    if (b.id.isEmpty()) b.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    b.name = json.value("name").toString();
    b.locked = json.value("locked").toBool();
    b.grid = json.value("grid").toBool(true);
    for (const QJsonValue& v : json.value("objects").toArray()) {
        const QJsonObject j = v.toObject();
        const int kind = int(kindKeys().indexOf(j.value("kind").toString()));
        if (kind < 0) continue;  // a kind this version doesn't know: left out, not guessed
        Object o;
        o.id = j.value("id").toString();
        if (o.id.isEmpty()) o.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        o.kind = Kind(kind);
        const QJsonArray r = j.value("rect").toArray();
        o.rect = snapped(QRect(r.at(0).toInt(), r.at(1).toInt(), r.at(2).toInt(240), r.at(3).toInt(160)), o.kind);
        o.label = j.value("label").toString();
        o.sql = j.value("sql").toString();
        o.x = j.value("x").toString();
        for (const QJsonValue& y : j.value("y").toArray()) o.y.append(y.toString());
        o.score = j.value("score").toString();
        o.detail = j.value("detail").toString();
        o.refresh = Refresh(std::max<qsizetype>(0, refreshKeys().indexOf(j.value("refresh").toString("manual"))));
        o.interval = std::clamp(j.value("interval").toInt(60), intervals().first(), intervals().last());
        o.name = j.value("name").toString();
        o.submit = Submit(std::max<qsizetype>(0, submitKeys().indexOf(j.value("submit").toString("enter"))));
        o.asSqlText = j.value("asSqlText").toBool();
        o.value = j.value("value").toString();
        for (const QJsonValue& c : j.value("choices").toArray()) o.choices.append(c.toString());
        o.profileId = j.value("profileId").toString();
        o.database = j.value("database").toString();
        o.format = j.value("format").toString();
        o.table = j.value("table").toString();
        b.objects.append(o);
    }
    for (const QJsonValue& v : json.value("links").toArray()) {
        const Link l{v.toObject().value("from").toString(), v.toObject().value("to").toString()};
        if (b.find(l.from) && b.find(l.to) && l.from != l.to && !b.links.contains(l)) b.links.append(l);
    }
    return b;
}

QJsonObject toJson(const QList<Board>& boards) {
    QJsonArray list;
    for (const Board& b : boards) list.append(toJson(b));
    return {{"boards", list}, {"version", 1}};
}

QList<Board> boardsFromJson(const QJsonObject& json) {
    QList<Board> out;
    for (const QJsonValue& v : json.value("boards").toArray()) out.append(fromJson(v.toObject()));
    return out;
}

Prepared prepare(const QString& sql, const QHash<QString, Value>& values) {
    Prepared out;
    namespace qp = rowan::queryparams;
    const QList<qp::Placeholder> found = qp::find(sql, qp::Format::Dollar, true);
    // SQL text first, pasted as written; then everything else bound.
    QString text;
    QList<qp::Placeholder> bound;
    int at = 0;
    for (const qp::Placeholder& p : found) {
        if (!values.contains(p.name)) {
            if (!out.missing.contains(p.name)) out.missing.append(p.name);
        }
        const Value v = values.value(p.name);
        if (v.asSqlText && values.contains(p.name)) {
            text += QStringView(sql).mid(at, p.start - at) + v.text;
        } else {
            text += QStringView(sql).mid(at, p.start - at);
            qp::Placeholder moved = p;
            moved.start = int(text.size());
            text += QStringView(sql).mid(p.start, p.length);
            bound.append(moved);
        }
        at = p.start + p.length;
    }
    text += QStringView(sql).mid(at);
    // Quoted, so the binding takes the value exactly: no NULL keyword, no stripping.
    QHash<QString, QString> typed;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        QString v = it.value().text;
        v.replace(QLatin1String("'"), QLatin1String("''"));
        typed.insert(it.key(), u'\'' + v + u'\'');
    }
    const qp::Bound b = qp::bind(text, bound, typed);
    out.sql = b.sql;
    out.params = b.params;
    return out;
}

}  // namespace rowan::metrics
