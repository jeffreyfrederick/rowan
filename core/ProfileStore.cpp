#include "ProfileStore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <atomic>

namespace rowan {

namespace {
std::atomic<quint64> savedRevision{0};
}

quint64 ProfileStore::revision() { return savedRevision.load(); }

QString safeModeKey(SafeMode mode) {
    switch (mode) {
    case SafeMode::Silent: return QStringLiteral("silent");
    case SafeMode::Alert1: return QStringLiteral("alert1");
    case SafeMode::Alert2: return QStringLiteral("alert2");
    case SafeMode::Safe1: return QStringLiteral("safe1");
    case SafeMode::Safe2: return QStringLiteral("safe2");
    }
    return QStringLiteral("silent");
}

SafeMode safeModeFromKey(const QString& key) {
    if (key == u"alert1") return SafeMode::Alert1;
    if (key == u"alert2") return SafeMode::Alert2;
    if (key == u"safe1") return SafeMode::Safe1;
    if (key == u"safe2") return SafeMode::Safe2;
    // Rowan's levels before Safe Mode: Confirm asked about writes, Strict wanted the name typed.
    if (key == u"confirm") return SafeMode::Alert2;
    if (key == u"strict") return SafeMode::Safe2;
    return SafeMode::Silent;
}

QString passwordModeKey(PasswordMode mode) {
    switch (mode) {
    case PasswordMode::Keychain: return QStringLiteral("keychain");
    case PasswordMode::Ask: return QStringLiteral("ask");
    case PasswordMode::None: return QStringLiteral("none");
    case PasswordMode::Command: return QStringLiteral("command");
    }
    return QStringLiteral("keychain");
}

PasswordMode passwordModeFromKey(const QString& key) {
    if (key == u"ask") return PasswordMode::Ask;
    if (key == u"none") return PasswordMode::None;
    if (key == u"command") return PasswordMode::Command;
    return PasswordMode::Keychain;
}

namespace {

// A group and every group under it.
bool within(const QString& group, const QString& parent) {
    return group == parent || group.startsWith(parent + QLatin1Char('/'));
}

}  // namespace

QJsonObject profileToJson(const ConnectionProfile& p) {
    QJsonObject o{{"id", p.id},
            {"name", p.name},
            {"host", p.host},
            {"port", p.port},
            {"database", p.database},
            {"user", p.user},
            {"sslMode", p.sslMode},
            {"sslRootCert", p.sslRootCert},
            {"sslCert", p.sslCert},
            {"sslKey", p.sslKey},
            {"lastUsed", p.lastUsed},
            {"safeMode", safeModeKey(p.safeMode)},
            {"readOnly", p.readOnlyConnection},
            {"color", p.color},
            {"label", p.label},
            {"group", p.group},
            {"passwordMode", passwordModeKey(p.passwordMode)},
            {"passwordCommand", p.passwordCommand},
            {"bootstrap", p.bootstrap},
            {"ssh", QJsonObject{{"enabled", p.ssh.enabled},
                                {"host", p.ssh.host},
                                {"port", p.ssh.port},
                                {"user", p.ssh.user},
                                {"useKey", p.ssh.useKey},
                                {"keyPath", p.ssh.keyPath},
                                {"passwordMode", passwordModeKey(p.ssh.passwordMode)}}}};
    if (!p.viewEncoding.isEmpty()) o["viewEncoding"] = p.viewEncoding;  // only when set, as older files have it
    return o;
}

ConnectionProfile profileFromJson(const QJsonObject& o) {
    ConnectionProfile p;
    p.id = o["id"].toString();
    p.name = o["name"].toString();
    p.host = o["host"].toString();
    p.port = o["port"].toInt(5432);
    p.database = o["database"].toString();
    p.user = o["user"].toString();
    p.sslMode = o["sslMode"].toString(QStringLiteral("prefer"));
    p.sslRootCert = o["sslRootCert"].toString();
    p.sslCert = o["sslCert"].toString();
    p.sslKey = o["sslKey"].toString();
    p.lastUsed = qint64(o["lastUsed"].toDouble());
    // Profiles from before Safe Mode kept a protection level, read-only among them.
    const QString legacy = o["protection"].toString();
    p.safeMode = safeModeFromKey(o.contains("safeMode") ? o["safeMode"].toString() : legacy);
    p.readOnlyConnection = o["readOnly"].toBool(false) || legacy == u"readOnly";
    p.color = o["color"].toString();
    p.label = o["label"].toString();
    p.group = o["group"].toString();
    p.passwordMode = passwordModeFromKey(o["passwordMode"].toString());
    p.passwordCommand = o["passwordCommand"].toString();
    p.bootstrap = o["bootstrap"].toString();
    p.viewEncoding = o["viewEncoding"].toString();
    const QJsonObject ssh = o["ssh"].toObject();
    p.ssh.enabled = ssh["enabled"].toBool(false);
    p.ssh.host = ssh["host"].toString();
    p.ssh.port = ssh["port"].toInt(22);
    p.ssh.user = ssh["user"].toString();
    p.ssh.useKey = ssh["useKey"].toBool(false);
    p.ssh.keyPath = ssh["keyPath"].toString();
    p.ssh.passwordMode = passwordModeFromKey(ssh["passwordMode"].toString());
    return p;
}

ProfileStore::ProfileStore(QString path) : path_(std::move(path)) {}

QString ProfileStore::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
           QStringLiteral("/connections.json");
}

QList<ConnectionSource> ProfileStore::sources() {
    QList<ConnectionSource> out;
    for (const QVariant& v : QSettings().value(QStringLiteral("connections/sources")).toList()) {
        const QVariantMap m = v.toMap();
        const ConnectionSource source{m.value(QStringLiteral("name")).toString().trimmed(), m.value(QStringLiteral("folder")).toString()};
        if (!source.name.isEmpty() && !source.folder.isEmpty()) out.append(source);
    }
    return out;
}

void ProfileStore::setSources(const QList<ConnectionSource>& sources) {
    QVariantList list;
    for (const ConnectionSource& s : sources)
        list.append(QVariantMap{{QStringLiteral("name"), s.name}, {QStringLiteral("folder"), QDir::cleanPath(s.folder)}});
    QSettings().setValue(QStringLiteral("connections/sources"), list);
    ++savedRevision;
}

QString ProfileStore::fileIn(const QString& folder) { return QDir(folder).filePath(QStringLiteral("connections.json")); }

QList<ProfileStore::Part> ProfileStore::parts() const {
    QList<Part> out{{QString(), path_}};
    if (path_ != defaultPath()) return out;  // a store for one file, as tests and imports use
    for (const ConnectionSource& source : sources()) out.append({source.name, fileIn(source.folder)});
    return out;
}

int ProfileStore::route(const QString& group, QString* inner) const {
    const QList<Part> all = parts();
    const QString top = group.section(QLatin1Char('/'), 0, 0);
    for (int i = 1; i < all.size(); ++i) {
        if (all[i].name.compare(top, Qt::CaseInsensitive) != 0) continue;
        if (inner) *inner = group.section(QLatin1Char('/'), 1);
        return i;
    }
    if (inner) *inner = group;
    return 0;
}

QString ProfileStore::outer(const Part& part, const QString& inner) {
    if (part.name.isEmpty()) return inner;
    return inner.isEmpty() ? part.name : part.name + QLatin1Char('/') + inner;
}

// The file was a list of connections; it's now an object with groups beside them.
// A file that's there but can't be read or parsed is an error, never an empty list:
// writing that back would wipe every connection in it.
ProfileStore::Contents ProfileStore::read(const QString& path) const {
    Contents out;
    if (!QFileInfo::exists(path)) return out;
    QFile file(path);
    // Sync clients and antivirus hold a file for a moment; try a few times first.
    constexpr int kOpenTries = 3;
    constexpr int kRetryMs = 40;
    bool opened = false;
    for (int i = 0; i < kOpenTries && !(opened = file.open(QIODevice::ReadOnly)); ++i) QThread::msleep(kRetryMs);
    if (!opened) {
        out.error = QObject::tr("%1 can't be read: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return out;
    }
    const QByteArray bytes = file.readAll();
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || (!doc.isArray() && !doc.isObject())) {
        if (bytes.trimmed().isEmpty()) return out;  // an empty file holds nothing to lose
        out.error = QObject::tr("%1 isn't valid JSON (%2 at character %3). Fix or restore it; Rowan won't save over it.")
                        .arg(QDir::toNativeSeparators(path), parse.errorString())
                        .arg(parse.offset);
        return out;
    }
    const QJsonArray connections = doc.isArray() ? doc.array() : doc.object()["connections"].toArray();
    for (const QJsonValue& value : connections) out.profiles.append(profileFromJson(value.toObject()));
    for (const QJsonValue& value : doc.object()["groups"].toArray()) out.groups.append(value.toString());
    return out;
}

bool ProfileStore::write(const QString& path, const Contents& contents) const {
    if (!contents.error.isEmpty()) return false;
    QDir().mkpath(QFileInfo(path).absolutePath());
    // The last good file stays beside it, for when a save goes wrong or a sync clobbers it.
    // And one that went bad since it was read is never written over.
    if (QFileInfo::exists(path)) {
        if (!read(path).error.isEmpty()) return false;
        const QString backup = path + QStringLiteral(".bak");
        QFile::remove(backup);
        QFile::copy(path, backup);
    }
    QJsonArray connections;
    for (const ConnectionProfile& p : contents.profiles) connections.append(profileToJson(p));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject{{"connections", connections}, {"groups", QJsonArray::fromStringList(contents.groups)}})
                   .toJson());
    const bool saved = file.commit();
    ++savedRevision;
    return saved;
}

QList<ConnectionProfile> ProfileStore::load() const {
    QList<ConnectionProfile> profiles;
    for (const Part& part : parts()) {
        for (ConnectionProfile p : read(part.path).profiles) {
            p.group = outer(part, p.group);
            p.source = part.name;
            profiles.append(p);
        }
    }
    std::stable_sort(profiles.begin(), profiles.end(),
                     [](const auto& a, const auto& b) { return a.lastUsed > b.lastUsed; });
    return profiles;
}

QStringList ProfileStore::problems() const {
    QStringList out;
    for (const Part& part : parts())
        if (const QString error = read(part.path).error; !error.isEmpty()) out.append(error);
    return out;
}

// Every group named anywhere: the stored ones, the ones connections sit in, their
// parents, and each source.
QStringList ProfileStore::groups() const {
    QStringList out;
    const auto add = [&out](QString group) {
        while (!group.isEmpty()) {
            if (!out.contains(group)) out.append(group);
            group = group.section(QLatin1Char('/'), 0, -2);
        }
    };
    for (const Part& part : parts()) {
        const Contents contents = read(part.path);
        add(part.name);
        for (const QString& group : contents.groups) add(outer(part, group));
        for (const ConnectionProfile& p : contents.profiles) add(outer(part, p.group));
    }
    std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    return out;
}

bool ProfileStore::addGroup(const QString& group) {
    QString inner;
    const Part part = parts().value(route(group.trimmed(), &inner));
    inner = inner.trimmed();
    if (inner.isEmpty()) return !group.trimmed().isEmpty();  // a source is a group already
    Contents contents = read(part.path);
    if (!contents.groups.contains(inner)) contents.groups.append(inner);
    return write(part.path, contents);
}

// Within one file, or across: a group dragged into a source moves its connections there.
bool ProfileStore::renameGroup(const QString& from, const QString& to) {
    if (from.isEmpty() || to.trimmed().isEmpty()) return false;
    QString fromInner, toInner;
    const QList<Part> all = parts();
    const int a = route(from, &fromInner), b = route(to.trimmed(), &toInner);
    if (fromInner.isEmpty() || toInner.isEmpty()) return false;  // sources are renamed in Settings
    const auto moved = [&](const QString& group) { return toInner + group.mid(fromInner.size()); };
    Contents source = read(all[a].path);
    if (!source.error.isEmpty()) return false;
    if (a == b) {
        for (QString& group : source.groups)
            if (within(group, fromInner)) group = moved(group);
        for (ConnectionProfile& p : source.profiles)
            if (within(p.group, fromInner)) p.group = moved(p.group);
        source.groups.removeDuplicates();
        return write(all[a].path, source);
    }
    Contents target = read(all[b].path);
    if (!target.error.isEmpty()) return false;
    for (const QString& group : std::as_const(source.groups))
        if (within(group, fromInner) && !target.groups.contains(moved(group))) target.groups.append(moved(group));
    for (ConnectionProfile p : std::as_const(source.profiles)) {
        if (!within(p.group, fromInner)) continue;
        p.group = moved(p.group);
        target.profiles.removeIf([&](const ConnectionProfile& q) { return q.id == p.id; });
        target.profiles.append(p);
    }
    source.groups.removeIf([&](const QString& g) { return within(g, fromInner); });
    source.profiles.removeIf([&](const ConnectionProfile& p) { return within(p.group, fromInner); });
    return write(all[b].path, target) && write(all[a].path, source);
}

QStringList ProfileStore::removeGroup(const QString& group) {
    QString inner;
    const Part part = parts().value(route(group, &inner));
    if (inner.isEmpty()) return {};  // a whole source goes from Settings, its file left alone
    Contents contents = read(part.path);
    if (!contents.error.isEmpty()) return {};
    QStringList removed;
    for (const ConnectionProfile& p : contents.profiles)
        if (within(p.group, inner)) removed.append(p.id);
    contents.profiles.removeIf([&](const ConnectionProfile& p) { return within(p.group, inner); });
    contents.groups.removeIf([&](const QString& g) { return within(g, inner); });
    if (!write(part.path, contents)) return {};
    return removed;
}

// Kept in the file its group points at; taken out of any other.
bool ProfileStore::upsert(ConnectionProfile& profile) {
    if (profile.id.isEmpty()) profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString inner;
    const QList<Part> all = parts();
    const int target = route(profile.group, &inner);
    bool ok = true;
    for (int i = 0; i < all.size(); ++i) {
        Contents contents = read(all[i].path);
        const auto it = std::find_if(contents.profiles.begin(), contents.profiles.end(), [&](const auto& p) { return p.id == profile.id; });
        if (i != target) {
            if (it == contents.profiles.end()) continue;
            contents.profiles.erase(it);
            ok = write(all[i].path, contents) && ok;
            continue;
        }
        ConnectionProfile stored = profile;
        stored.group = inner;
        stored.source.clear();
        if (it != contents.profiles.end()) *it = stored;
        else contents.profiles.append(stored);
        ok = write(all[i].path, contents) && ok;
    }
    profile.source = all[target].name;
    return ok;
}

bool ProfileStore::remove(const QString& id) {
    bool ok = true;
    for (const Part& part : parts()) {
        Contents contents = read(part.path);
        // It might be in a file that can't be read: not gone, so its passwords stay.
        if (!contents.error.isEmpty()) ok = false;
        if (contents.profiles.removeIf([&](const auto& p) { return p.id == id; }) == 0) continue;
        ok = write(part.path, contents) && ok;
    }
    return ok;
}

bool ProfileStore::touch(const QString& id) {
    for (const Part& part : parts()) {
        Contents contents = read(part.path);
        for (ConnectionProfile& p : contents.profiles) {
            if (p.id != id) continue;
            p.lastUsed = QDateTime::currentMSecsSinceEpoch();
            return write(part.path, contents);
        }
    }
    return false;
}

}  // namespace rowan
