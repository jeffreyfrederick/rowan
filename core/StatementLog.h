#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>

namespace rowan {

// Every statement a driver sends, for the console. Drivers call record() from
// their worker threads; listeners get entries on their own thread.
class StatementLog : public QObject {
    Q_OBJECT
public:
    // The console filter: Data is what the user runs, edits and commits;
    // Meta is what Rowan reads for itself (catalog, counts, refreshes on a timer).
    enum class Kind { Data, Meta };

    struct Entry {
        QString source;  // which connection and database, see sourceFor()
        QString sql;
        QDateTime at;
        Kind kind = Kind::Meta;
    };

    static StatementLog& instance();

    // "profile id/database": what a console filters on.
    static QString sourceFor(const QString& connection, const QString& database);

    // Thread-safe. The entry takes the kind its thread is in, see As.
    void record(const QString& source, const QString& sql);

    // While one lives, what its thread sends is logged as that kind; Meta otherwise.
    // They nest, so a catalog read inside a user's run can still be Meta.
    class As {
    public:
        explicit As(Kind kind);
        ~As();
        As(const As&) = delete;
        As& operator=(const As&) = delete;

    private:
        Kind was_;
    };
    static Kind currentKind();

    // While one lives, what its thread sends isn't logged: the steps around a
    // statement (its cursor, savepoint and transaction) that would bury the statement.
    class Quiet {
    public:
        Quiet();
        ~Quiet();
        Quiet(const Quiet&) = delete;
        Quiet& operator=(const Quiet&) = delete;

    private:
        bool was_;
    };

signals:
    void logged(const rowan::StatementLog::Entry& entry);

private:
    StatementLog();
};

}  // namespace rowan

Q_DECLARE_METATYPE(rowan::StatementLog::Entry)
