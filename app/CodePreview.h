#pragma once

#include <QPointer>
#include <QWidget>

#include "SchemaChange.h"
#include "Types.h"

class QLabel;
class QTextEdit;
class QPushButton;
class QStackedWidget;

namespace uikit {
class EmptyState;
class FramelessWindow;
}

// The exact SQL a commit will send, grouped by table, with Commit and Discard.
// The popover and its window each show one.
class CodePreviewContent : public QWidget {
    Q_OBJECT
public:
    explicit CodePreviewContent(bool inWindow, QWidget* parent = nullptr);

    void setChanges(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan);
    // where names the table and row, when the failure can be placed.
    void showFailure(const QString& error, int failedStatement, const QString& where = {});
    // Stops the commit before anything is sent, offering to show the row.
    void showBlocked(const QString& message);
    void setBusy(bool busy);
    void clickCommit();

    QString sqlText() const;
    QString failureText() const { return failure_; }
    int changeCount() const { return count_; }
    QTextEdit* view() const { return view_; }
    // The height its contents need at its current width.
    int contentHeight() const;
    QPushButton* commitButton() const { return commit_; }

signals:
    void commitRequested();
    void discardRequested();
    void windowRequested();
    void showRowRequested();
    void contentChanged();  // new SQL or an error: the popover fits itself again

private:
    void markFailed();

    QLabel* title_;
    QStackedWidget* pages_;
    QTextEdit* view_;
    uikit::EmptyState* empty_;
    QLabel* error_;
    QPushButton* commit_;
    QPushButton* discard_;
    QPushButton* showRow_;
    QList<std::pair<int, int>> lines_;  // each statement's first and last line, in order
    int count_ = 0;
    int failed_ = -1;
    QString failure_;
};

// Preview's popover, under the toolbar's Preview button. Open in Window moves the
// preview to a window of its own that stays up while editing and follows the changes.
class CodePreview : public QWidget {
    Q_OBJECT
public:
    explicit CodePreview(uikit::FramelessWindow* host);

    // Shows near anchor (in the host's coordinates).
    void present(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan, const QRect& anchor);
    void close();
    bool isOpen() const { return open_; }
    CodePreviewContent* content() const { return content_; }

    // The window, when it's open: Workspace keeps it up to date.
    uikit::FramelessWindow* window() const { return window_; }
    CodePreviewContent* windowContent() const { return windowContent_; }
    void openWindow(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan);

    // Where a failure or a block shows: the popover when it's up, else the window.
    CodePreviewContent* shown() const;

signals:
    void commitRequested();
    void discardRequested();
    void showRowRequested();
    void windowRequested();  // Open in Window, from the popover

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QRect cardRect(int height) const;
    void place();
    void wire(CodePreviewContent* content);

    uikit::FramelessWindow* host_;
    CodePreviewContent* content_;
    QPointer<uikit::FramelessWindow> window_;
    QPointer<CodePreviewContent> windowContent_;
    QRect anchor_;
    bool open_ = false;
};
