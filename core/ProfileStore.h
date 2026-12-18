#pragma once

#include <QList>
#include <QString>

#include <QJsonObject>
#include <QStringList>

#include "Types.h"

namespace rowan {

// Connection profiles as a JSON file. Passwords never go here; see SecretStore.
QJsonObject profileToJson(const ConnectionProfile& profile);
ConnectionProfile profileFromJson(const QJsonObject& object);

// Settings > Connections > Connection Sources: a shared folder, like one in Dropbox,
// whose connections.json joins the list. Its connections show under a top-level
// group named after it, and a connection's group decides which file it's kept in.
struct ConnectionSource {
    QString name;
    QString folder;
    bool operator==(const ConnectionSource&) const = default;
};

class ProfileStore {
public:
    explicit ProfileStore(QString path = defaultPath());

    static QString defaultPath();
    static QList<ConnectionSource> sources();
    static void setSources(const QList<ConnectionSource>& sources);
    static QString fileIn(const QString& folder);  // the connections file a source keeps
    // Goes up with every change this app saves, so a copy read earlier knows it's stale.
    static quint64 revision();

    QList<ConnectionProfile> load() const;  // most recently used first
    // Files that are there but can't be read or parsed, one line each with the reason.
    // Their connections are missing from load(), and nothing is ever written over
    // them: every change touching one fails until it's fixed.
    QStringList problems() const;
    bool upsert(ConnectionProfile& profile);
    bool remove(const QString& id);
    bool touch(const QString& id);

    // Folders in the welcome window, like "Clients/Acme". A group holds its
    // connections and any groups under it; empty ones are kept too.
    QStringList groups() const;
    bool addGroup(const QString& group);
    bool renameGroup(const QString& from, const QString& to);
    // Removes the group, the groups under it and their connections; returns the
    // connections' ids, so their passwords can go too.
    QStringList removeGroup(const QString& group);

private:
    struct Contents {
        QList<ConnectionProfile> profiles;
        QStringList groups;
        QString error;  // set when the file is there but unusable
    };
    // This computer's file first, then each source's (the default store only).
    struct Part {
        QString name;  // empty for this computer's
        QString path;
    };
    QList<Part> parts() const;
    // Which part a group shown in the list belongs to, and its name inside that part.
    int route(const QString& group, QString* inner) const;
    static QString outer(const Part& part, const QString& inner);
    Contents read(const QString& path) const;
    bool write(const QString& path, const Contents& contents) const;

    QString path_;
};

}  // namespace rowan
