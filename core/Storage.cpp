#include "Storage.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSettings>
#include <QStandardPaths>

#include "LocalStore.h"
#include "QueryLibrary.h"

namespace rowan::storage {
namespace {

constexpr auto kFolderKey = "storage/folder";

// The real path where it exists, so a link or a different case can't hide that two are one.
QString resolved(const QString& path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical);
}

bool samePath(const QString& a, const QString& b) {
    return resolved(a).compare(resolved(b), Qt::CaseInsensitive) == 0;
}

// True when inner sits somewhere below outer.
bool isInside(const QString& inner, const QString& outer) {
    QString base = resolved(outer);
    if (!base.endsWith(u'/')) base += u'/';
    return resolved(inner).startsWith(base, Qt::CaseInsensitive);
}

bool hasFiles(const QString& folder) {
    QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    return it.hasNext();
}

bool sameContents(const QString& a, const QString& b) {
    QFile x(a);
    QFile y(b);
    if (!x.open(QIODevice::ReadOnly) || !y.open(QIODevice::ReadOnly) || x.size() != y.size()) return false;
    constexpr qint64 kChunk = 1 << 20;
    while (!x.atEnd())
        if (x.read(kChunk) != y.read(kChunk)) return false;
    return true;
}

// A rename where it can; across drives, a copy checked file by file before the old
// folder goes to the Recycle Bin. A failed copy is undone and the old folder kept.
bool moveFolder(const QString& from, const QString& to) {
    if (!QFileInfo::exists(from)) return true;
    if (samePath(from, to) || isInside(to, from) || isInside(from, to)) return false;
    QDir().mkpath(QFileInfo(to).absolutePath());
    QDir(to).removeRecursively();  // has no files, or the rename can't take its place
    if (QDir().rename(from, to)) return true;

    QStringList files;
    QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) files.append(it.next());
    bool ok = QDir().mkpath(to);
    for (const QString& file : files) {
        if (!ok) break;
        const QString target = QDir(to).filePath(QDir(from).relativeFilePath(file));
        ok = QDir().mkpath(QFileInfo(target).absolutePath()) && QFile::copy(file, target) && sameContents(file, target);
    }
    if (!ok) {
        QDir(to).removeRecursively();
        return false;
    }
    if (!QFile::moveToTrash(from)) QDir(from).removeRecursively();
    return true;
}

}  // namespace

QString defaultFolder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); }

QString folder() {
    const QString chosen = QSettings().value(kFolderKey).toString();
    return chosen.isEmpty() ? defaultFolder() : chosen;
}

QString queriesRoot() { return QDir(folder()).filePath(QStringLiteral("Queries")); }
QString historyPath() { return QDir(folder()).filePath(QStringLiteral("history.sqlite")); }

QString moveTo(const QString& chosen) {
    const QString target = chosen.isEmpty() ? defaultFolder() : QDir::cleanPath(chosen);
    // Inside the saved queries the copy would land in what it copies, and the old
    // folder's removal would take both.
    const QString current = QueryLibrary::instance().root();
    if (samePath(target, current) || isInside(target, current))
        return QObject::tr("Choose a folder outside %1, where the saved queries are now.").arg(QDir::toNativeSeparators(current));
    if (!QDir().mkpath(target)) return QObject::tr("Couldn't make the folder %1.").arg(QDir::toNativeSeparators(target));
    QueryLibrary& library = QueryLibrary::instance();
    const QString root = QDir(target).filePath(QStringLiteral("Queries"));
    if (!samePath(root, library.root())) {
        library.flush();
        library.unwatch(library.root());
        if (!hasFiles(root) && !moveFolder(library.root(), root))
            return QObject::tr("Couldn't move the saved queries to %1.").arg(QDir::toNativeSeparators(root));
        library.setRoot(root);
    }
    LocalStore::instance().moveTo(QDir(target).filePath(QStringLiteral("history.sqlite")));
    if (samePath(target, defaultFolder())) QSettings().remove(kFolderKey);
    else QSettings().setValue(kFolderKey, target);
    return {};
}

}  // namespace rowan::storage
