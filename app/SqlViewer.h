#pragma once

#include "QueryLibrary.h"
#include "uikit/FramelessWindow.h"

class ConfirmSheet;
class FindBar;
class SqlEditor;

// A .sql file in a window of its own, tied to no connection: highlighting, find
// and replace, beautify and uglify, and saving, but nothing runs. Opened from the
// welcome window, or by starting Rowan with a .sql file.
class SqlViewer : public uikit::FramelessWindow {
    Q_OBJECT
public:
    // The window showing that file, raised, or a new one. An empty path is a new file.
    static SqlViewer* open(const QString& path = {});

    SqlEditor* editor() const { return editor_; }
    FindBar* findBar() const { return find_; }
    const QString& file() const { return file_; }
    bool isEdited() const;
    bool isLoading() const { return loading_; }
    void save();
    void saveAs();

signals:
    // A close that asked ended with the window still open.
    void closeCancelled();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    explicit SqlViewer(const QString& path);
    void load(const QString& path);
    void updateTitle();
    void write(const rowan::QueryLibrary::FileStamp& expected);
    void askChangedOnDisk();
    void stopClosing();
    SqlEditor* editor_;
    FindBar* find_;
    ConfirmSheet* confirm_;
    QString file_;
    QString saved_;
    rowan::QueryLibrary::FileStamp stamp_;  // the file as last read or written here
    bool closing_ = false;
    bool loading_ = false;  // the file is being read
};
