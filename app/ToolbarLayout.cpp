#include "ToolbarLayout.h"

#include <QSettings>

namespace {

constexpr auto kItemsKey = "toolbar/items";

}  // namespace

ToolbarLayout& ToolbarLayout::instance() {
    static ToolbarLayout layout;
    return layout;
}

ToolbarLayout::ToolbarLayout() { reload(); }

// The names the items go by.
QList<ToolbarLayout::Item> ToolbarLayout::catalog() {
    return {{QStringLiteral("left"), tr("Left"), QStringLiteral("panel-left")},
            {QStringLiteral("connection"), tr("Connection"), QStringLiteral("plug")},
            {QStringLiteral("commit"), tr("Discard / Preview / Commit"), QStringLiteral("circle-check")},
            {QStringLiteral("safeMode"), tr("Safe Mode"), QStringLiteral("shield")},
            {QStringLiteral("database"), tr("Database"), QStringLiteral("database")},
            {QStringLiteral("sql"), tr("SQL File"), QStringLiteral("file-code")},
            {QStringLiteral("status"), tr("Status"), QStringLiteral("monitor")},
            {QStringLiteral("notifications"), tr("Notifications"), QStringLiteral("bell")},
            {QStringLiteral("reload"), tr("Reload"), QStringLiteral("refresh-cw")},
            {QStringLiteral("metrics"), tr("Metrics"), QStringLiteral("layout-dashboard")},
            {QStringLiteral("command"), tr("Open Anything"), QStringLiteral("search")},
            {QStringLiteral("panels"), tr("Panels"), QStringLiteral("panel-right")},
            {QStringLiteral("connect"), tr("Connect"), QStringLiteral("cable")},
            {QStringLiteral("user"), tr("User"), QStringLiteral("users")},
            {QStringLiteral("workspaces"), tr("Workspaces"), QStringLiteral("layers")},
            {QStringLiteral("separator"), tr("Separator"), QStringLiteral("separator-vertical"), true},
            {QStringLiteral("space"), tr("Space"), QStringLiteral("space"), true},
            {QStringLiteral("flexibleSpace"), tr("Flexible Space"), QStringLiteral("move-horizontal"), true}};
}

ToolbarLayout::Item ToolbarLayout::item(const QString& id) {
    for (const Item& i : catalog())
        if (i.id == id) return i;
    return {};
}

QStringList ToolbarLayout::defaults() {
    return {QStringLiteral("left"),     QStringLiteral("connection"), QStringLiteral("separator"),     QStringLiteral("commit"),
            QStringLiteral("safeMode"), QStringLiteral("database"),   QStringLiteral("sql"),           QStringLiteral("status"),
            QStringLiteral("notifications"), QStringLiteral("reload"), QStringLiteral("metrics"),      QStringLiteral("command"),
            QStringLiteral("panels")};
}

void ToolbarLayout::reload() {
    const QSettings settings;
    if (!settings.contains(kItemsKey)) {
        items_ = defaults();
        return;
    }
    // Unknown ids (from a later version) and second copies of single items are dropped.
    QStringList kept;
    for (const QString& id : settings.value(kItemsKey).toStringList()) {
        const Item i = item(id);
        if (i.id.isEmpty() || (!i.repeats && kept.contains(id))) continue;
        kept.append(id);
    }
    items_ = kept;
}

void ToolbarLayout::setItems(const QStringList& items) {
    if (items == items_) return;
    items_ = items;
    if (items == defaults()) QSettings().remove(kItemsKey);
    else QSettings().setValue(kItemsKey, items);
    emit changed();
}

void ToolbarLayout::restoreDefaults() { setItems(defaults()); }

void ToolbarLayout::split(const QStringList& items, QStringList* leading, QStringList* trailing) {
    qsizetype divider = items.indexOf(QStringLiteral("status"));
    if (divider < 0) divider = items.indexOf(QStringLiteral("flexibleSpace"));
    if (divider < 0) {
        *leading = items;
        trailing->clear();
        return;
    }
    *leading = items.mid(0, divider);
    *trailing = items.mid(divider + 1);
}
