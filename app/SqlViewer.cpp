#include "SqlViewer.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "FindBar.h"
#include "QueryLibrary.h"
#include "QuerySheets.h"
#include "QueryView.h"
#include "SqlEditor.h"
#include "VimMode.h"
#include "uikit/StatusBar.h"
#include "uikit/TitleBar.h"

namespace {

constexpr QSize kWindowSize(900, 640);
const QChar kEditedDot(0x2022);

QList<QPointer<SqlViewer>>& viewers() {
    static QList<QPointer<SqlViewer>> list;
    return list;
}

}  // namespace

SqlViewer* SqlViewer::open(const QString& path) {
    const QString file = path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (const QPointer<SqlViewer>& viewer : viewers()) {
        if (!viewer || file.isEmpty() || viewer->file_.compare(file, Qt::CaseInsensitive) != 0) continue;
        viewer->show();
        viewer->raise();
        viewer->activateWindow();
        return viewer;
    }
    auto* viewer = new SqlViewer(file);
    viewers().append(viewer);
    viewer->show();
    viewer->activateWindow();
    return viewer;
}

SqlViewer::SqlViewer(const QString& path) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName(QStringLiteral("SqlViewer"));
    statusBar()->hide();
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    editor_ = new SqlEditor(page);
    editor_->setObjectName(QStringLiteral("SqlViewerEditor"));
    find_ = new FindBar(editor_, page);
    layout->addWidget(find_);
    layout->addWidget(editor_, 1);
    setContent(page);
    confirm_ = new ConfirmSheet(this);
    resize(kWindowSize);

    // Its own keys, since no workspace is around to give them.
    const auto key = [this](const QKeySequence& sequence, std::function<void()> run) {
        auto* shortcut = new QShortcut(sequence, this);
        connect(shortcut, &QShortcut::activated, this, std::move(run));
    };
    key(QKeySequence(Qt::CTRL | Qt::Key_S), [this] { save(); });
    key(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] { saveAs(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_O), [] {
        const QString path = QueryView::fileChooser()(false, QSettings().value(QStringLiteral("files/lastFolder")).toString());
        if (!path.isEmpty()) open(path);
    });
    key(QKeySequence(Qt::CTRL | Qt::Key_W), [this] { close(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_F), [this] { find_->openFind(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_H), [this] { find_->openReplace(); });
    key(QKeySequence(Qt::Key_F3), [this] { find_->findNext(); });
    key(QKeySequence(Qt::SHIFT | Qt::Key_F3), [this] { find_->findPrevious(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_I), [this] { editor_->formatSql(); });
    key(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), [this] { editor_->uglifySql(); });
    connect(editor_, &QPlainTextEdit::textChanged, this, &SqlViewer::updateTitle);
    connect(editor_->vim(), &VimMode::writeRequested, this, &SqlViewer::save);
    load(path);
}

// Read on the library's worker; until it's in, the editor is read-only and Save waits.
void SqlViewer::load(const QString& path) {
    file_ = path;
    saved_.clear();
    stamp_ = {};
    editor_->setPlainText({});
    updateTitle();
    if (path.isEmpty()) return;
    loading_ = true;
    editor_->setReadOnly(true);
    rowan::QueryLibrary::instance().read(path, this, [this, path](const rowan::QueryLibrary::SqlFile& read) {
        loading_ = false;
        editor_->setReadOnly(false);
        if (!read.ok) {
            // Not tied to the file, so a save can't write an empty or partial copy over it.
            file_.clear();
            confirm_->ask(tr("Couldn't open \"%1\"").arg(QFileInfo(path).fileName()), read.error, {tr("OK")}, [](int) {});
        } else {
            saved_ = read.text;
            stamp_ = read.stamp;
            editor_->setPlainText(saved_);
            rowan::QueryLibrary::noteRecentFile(file_);
        }
        updateTitle();
    });
}

bool SqlViewer::isEdited() const { return editor_->toPlainText() != saved_; }

void SqlViewer::updateTitle() {
    const QString name = file_.isEmpty() ? tr("Untitled.sql") : QFileInfo(file_).fileName();
    const QString title = (isEdited() ? QString(kEditedDot) + u' ' : QString()) + name;
    setWindowTitle(title);
    titleBar()->setBreadcrumb({title});
    titleBar()->setToolTip(file_.isEmpty() ? QString() : QDir::toNativeSeparators(file_));
}

void SqlViewer::save() {
    if (loading_) {
        stopClosing();
        return;
    }
    if (file_.isEmpty()) {
        saveAs();
        return;
    }
    write(stamp_);
}

// Not over a file someone else changed since it was read here, as the editor's tabs
// do; a null expected writes regardless.
void SqlViewer::write(const rowan::QueryLibrary::FileStamp& expected) {
    const QString sql = editor_->toPlainText();
    QPointer<SqlViewer> self(this);
    rowan::QueryLibrary::instance().save(file_, sql, expected, this, [self, sql](const rowan::QueryLibrary::Saved& saved) {
        if (!self) return;
        if (saved.conflict) {
            self->askChangedOnDisk();
            return;
        }
        if (!saved.error.isEmpty()) {
            self->stopClosing();
            self->confirm_->ask(tr("Couldn't save \"%1\"").arg(QFileInfo(saved.path).fileName()), saved.error, {tr("OK")},
                                [](int) {});
            return;
        }
        self->saved_ = sql;
        self->stamp_ = saved.stamp;
        self->updateTitle();
        if (self->closing_) self->close();
    });
}

// Keep this window's text, overwriting the file, or take the file's.
void SqlViewer::askChangedOnDisk() {
    confirm_->ask(tr("\"%1\" changed on disk").arg(QFileInfo(file_).fileName()),
                  tr("It was changed outside Rowan since this window read it. Save this text over it, or load the file's?"),
                  {tr("Cancel"), tr("Load File"), tr("Overwrite")}, [this](int choice) {
        if (choice == 2) {
            write({});
            return;
        }
        stopClosing();
        if (choice == 1) load(file_);
    }, 2);
}

void SqlViewer::saveAs() {
    const QString start = file_.isEmpty()
                              ? QSettings().value(QStringLiteral("files/lastFolder"),
                                                  QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString() +
                                    QStringLiteral("/Untitled.sql")
                              : file_;
    QString path = QueryView::fileChooser()(true, start);
    if (path.isEmpty()) {
        stopClosing();
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".sql");
    QSettings().setValue(QStringLiteral("files/lastFolder"), QFileInfo(path).absolutePath());
    if (QDir::cleanPath(path).compare(file_, Qt::CaseInsensitive) != 0) stamp_ = {};  // the picker asked about replacing it
    file_ = QDir::cleanPath(path);
    rowan::QueryLibrary::noteRecentFile(file_);
    save();
}

// A close that was going to follow a save won't: it failed or was called off.
void SqlViewer::stopClosing() {
    if (std::exchange(closing_, false)) emit closeCancelled();
}

// Unsaved edits ask first: Save, Don't Save, or Cancel.
void SqlViewer::closeEvent(QCloseEvent* event) {
    if (!isEdited()) {
        FramelessWindow::closeEvent(event);
        return;
    }
    event->ignore();
    const QString name = file_.isEmpty() ? tr("Untitled.sql") : QFileInfo(file_).fileName();
    confirm_->ask(tr("Save changes to \"%1\"?").arg(name), tr("Your changes are lost if you don't save them."),
                  {tr("Cancel"), tr("Don't Save"), tr("Save")}, [this](int choice) {
        if (choice == 1) {
            saved_ = editor_->toPlainText();  // nothing left to ask about
            close();
        } else if (choice == 2) {
            closing_ = true;
            save();
        } else {
            emit closeCancelled();
        }
    });
}
