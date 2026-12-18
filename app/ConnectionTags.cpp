#include "ConnectionTags.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

using rowan::SafeMode;

namespace connectiontags {
namespace {

const QString kCustomKey = QStringLiteral("tags/custom");
const QString kColorsKey = QStringLiteral("tags/colors");    // built-in name → color
const QString kRemovedKey = QStringLiteral("tags/removed");  // built-in names taken off the list

QString tr(const char* text) { return QCoreApplication::translate("ConnectionTags", text); }

QList<Tag> custom() {
    QList<Tag> out;
    const QJsonArray stored = QJsonDocument::fromJson(QSettings().value(kCustomKey).toByteArray()).array();
    for (const QJsonValue& value : stored) {
        const QJsonObject o = value.toObject();
        const QString name = o["name"].toString().trimmed();
        if (name.isEmpty()) continue;
        // Tags made before Safe Mode kept a protection level, read-only among them.
        const QString legacy = o["protection"].toString();
        out.append({name, o["color"].toString(),
                    rowan::safeModeFromKey(o.contains("safeMode") ? o["safeMode"].toString() : legacy),
                    o["readOnly"].toBool(false) || legacy == u"readOnly", false});
    }
    return out;
}

void store(const QList<Tag>& tags) {
    QJsonArray out;
    for (const Tag& tag : tags)
        out.append(QJsonObject{{"name", tag.name},
                               {"color", tag.color},
                               {"safeMode", rowan::safeModeKey(tag.safeMode)},
                               {"readOnly", tag.readOnly}});
    QSettings().setValue(kCustomKey, QJsonDocument(out).toJson(QJsonDocument::Compact));
}

}  // namespace

// The five built-in tags, as they come. Production asks the most: the mistakes that matter happen there.
QList<Tag> originals() {
    return {{tr("Local"), QStringLiteral("green"), SafeMode::Silent, false, true},
            {tr("Development"), QStringLiteral("blue"), SafeMode::Silent, false, true},
            {tr("Testing"), QStringLiteral("purple"), SafeMode::Silent, false, true},
            {tr("Staging"), QStringLiteral("orange"), SafeMode::Alert2, false, true},
            {tr("Production"), QStringLiteral("red"), SafeMode::Safe2, false, true}};
}

// The originals as they've been recolored, less any removed.
QList<Tag> builtIn() {
    const QSettings settings;
    const QVariantMap colors = settings.value(kColorsKey).toMap();
    const QStringList removed = settings.value(kRemovedKey).toStringList();
    QList<Tag> out;
    for (Tag tag : originals()) {
        if (removed.contains(tag.name, Qt::CaseInsensitive)) continue;
        if (colors.contains(tag.name)) tag.color = colors.value(tag.name).toString();
        out.append(tag);
    }
    return out;
}

QString defaultColor(const QString& name) {
    for (const Tag& tag : originals())
        if (tag.name.compare(name, Qt::CaseInsensitive) == 0) return tag.color;
    return {};
}

void setColor(const QString& name, const QString& color) {
    for (const Tag& tag : originals())
        if (tag.name.compare(name, Qt::CaseInsensitive) == 0) {
            QSettings settings;
            QVariantMap colors = settings.value(kColorsKey).toMap();
            if (color == tag.color) colors.remove(tag.name);
            else colors.insert(tag.name, color);
            settings.setValue(kColorsKey, colors);
            return;
        }
    Tag tag = find(name);
    if (tag.name.isEmpty()) return;
    tag.color = color;
    save(tag);
}

void restoreBuiltIns() {
    QSettings settings;
    settings.remove(kColorsKey);
    settings.remove(kRemovedKey);
}

QList<Tag> all() { return builtIn() + custom(); }

Tag find(const QString& name) {
    for (const Tag& tag : all())
        if (tag.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0) return tag;
    return {};
}

void save(const Tag& tag) {
    if (tag.name.trimmed().isEmpty()) return;
    // A built-in name stays the built-in tag; one that was removed comes back.
    for (const Tag& known : originals())
        if (known.name.compare(tag.name.trimmed(), Qt::CaseInsensitive) == 0) {
            QSettings settings;
            QStringList removed = settings.value(kRemovedKey).toStringList();
            removed.removeIf([&](const QString& name) { return name.compare(known.name, Qt::CaseInsensitive) == 0; });
            settings.setValue(kRemovedKey, removed);
            return;
        }
    QList<Tag> tags = custom();
    bool replaced = false;
    for (Tag& existing : tags)
        if (existing.name.compare(tag.name, Qt::CaseInsensitive) == 0) {
            existing = {tag.name.trimmed(), tag.color, tag.safeMode, tag.readOnly, false};
            replaced = true;
        }
    if (!replaced) tags.append({tag.name.trimmed(), tag.color, tag.safeMode, tag.readOnly, false});
    store(tags);
}

void remove(const QString& name) {
    for (const Tag& known : originals())
        if (known.name.compare(name, Qt::CaseInsensitive) == 0) {
            QSettings settings;
            QStringList removed = settings.value(kRemovedKey).toStringList();
            if (!removed.contains(known.name)) removed.append(known.name);
            settings.setValue(kRemovedKey, removed);
            return;
        }
    QList<Tag> tags = custom();
    tags.removeIf([&](const Tag& tag) { return tag.name.compare(name, Qt::CaseInsensitive) == 0; });
    store(tags);
}

QString safeModeTitle(SafeMode mode) {
    switch (mode) {
    case SafeMode::Silent: return tr("Silent Mode");
    case SafeMode::Alert1: return tr("Alert Mode 1");
    case SafeMode::Alert2: return tr("Alert Mode 2");
    case SafeMode::Safe1: return tr("Safe Mode 1");
    case SafeMode::Safe2: return tr("Safe Mode 2");
    }
    return {};
}

QString safeModeHint(SafeMode mode) {
    switch (mode) {
    case SafeMode::Silent: return tr("Sends queries without a warning.");
    case SafeMode::Alert1: return tr("Asks before any query is sent.");
    case SafeMode::Alert2: return tr("Asks before a query is sent, except SELECT, EXPLAIN and SHOW.");
    case SafeMode::Safe1: return tr("Asks for the database password before any query is sent.");
    case SafeMode::Safe2: return tr("Asks for the database password, except for SELECT, EXPLAIN and SHOW.");
    }
    return {};
}

QString safeModeIcon(SafeMode mode) {
    switch (mode) {
    case SafeMode::Silent: return QStringLiteral("shield");
    case SafeMode::Alert1:
    case SafeMode::Alert2: return QStringLiteral("shield-alert");
    case SafeMode::Safe1:
    case SafeMode::Safe2: return QStringLiteral("shield-check");
    }
    return QStringLiteral("shield");
}

}  // namespace connectiontags
