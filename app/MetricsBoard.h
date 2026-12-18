#pragma once

#include <QHash>
#include <QPointer>
#include <QWidget>

#include <functional>

#include "Metrics.h"
#include "Session.h"
#include "Types.h"

class ChartCanvas;
class ConfirmSheet;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QTableWidget;
class QTimer;
class MetricsBoard;
class FrameGrips;
class SqlEditor;

namespace uikit {
class FramelessWindow;
class IconButton;
class SlidePanel;
}

// Every board, in one file in the app's data folder, saved a moment after each change.
class BoardStore : public QObject {
    Q_OBJECT
public:
    static BoardStore& instance();
    static QString path();
    QList<rowan::metrics::Board>& boards() { return boards_; }
    rowan::metrics::Board* find(const QString& id);
    void changed();  // saves soon
    void saveNow();
    void reload();   // from the file, for tests

private:
    BoardStore();
    QList<rowan::metrics::Board> boards_;
    QTimer* save_;
};

// One object on the canvas: its label and status on top, what it shows below, a
// handle on the right to link it, and edges to resize it.
class ObjectFrame : public QWidget {
    Q_OBJECT
public:
    ObjectFrame(const QString& id, MetricsBoard* board, QWidget* parent);
    QString id() const { return id_; }
    void rebuild();  // after its settings change
    void showResult(const rowan::QueryResult& result);
    void showMessage(const QString& text, bool error = false);
    void setBusy(bool busy);
    QPoint handle() const;  // the link handle's centre, in the frame

    // What tests and the board reach for.
    QTableWidget* table() const { return table_; }
    ChartCanvas* chart() const { return chart_; }
    QLabel* score() const { return score_; }
    QLabel* detail() const { return detail_; }
    QLineEdit* input() const { return input_; }
    QComboBox* dropdown() const { return dropdown_; }
    QPushButton* button() const { return button_; }
    QLabel* message() const { return message_; }
    uikit::IconButton* refreshButton() const { return refresh_; }
    // Over the content, taking the mouse only where a press moves, resizes or links.
    QWidget* grips() const;
    void updateGrips();  // after a resize, a lock or the header changing

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    friend class FrameGrips;
    enum class Drag { None, Move, Resize, Link };
    Drag dragAt(const QPoint& pos) const;
    static Qt::CursorShape cursorFor(Drag drag, Qt::Edges edges, bool pressed);
    Qt::Edges edgesAt(const QPoint& pos) const;  // which sides a press there resizes
    Qt::Edges edges_;
    const rowan::metrics::Object* object() const;

    QString id_;
    MetricsBoard* board_;
    QLabel* title_;
    QLabel* status_;
    uikit::IconButton* refresh_;
    QWidget* body_ = nullptr;
    QTableWidget* table_ = nullptr;
    ChartCanvas* chart_ = nullptr;
    QLabel* score_ = nullptr;
    QLabel* detail_ = nullptr;
    QLineEdit* input_ = nullptr;
    QComboBox* dropdown_ = nullptr;
    QPushButton* button_ = nullptr;
    QLabel* message_ = nullptr;
    FrameGrips* grips_ = nullptr;
    Drag drag_ = Drag::None;
    QPoint pressAt_;
    QRect startRect_;
    bool moved_ = false;
};

// The canvas the frames sit on: a dot grid, and lines for the links.
class BoardCanvas : public QWidget {
    Q_OBJECT
public:
    explicit BoardCanvas(MetricsBoard* board, QWidget* parent);
    void setLinking(const QPoint& from, const QPoint& to);  // a link being drawn; null to stop
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    MetricsBoard* board_;
    QPoint linkFrom_, linkTo_;
};

// The Metrics Board: boards on the left, and the board's canvas of charts,
// tables, scoreboards and controls, each loading from SQL on a schedule or when a
// linked control sends. Runs on connections of its own, never the workspace's.
class MetricsBoard : public QWidget {
    Q_OBJECT
public:
    MetricsBoard(uikit::FramelessWindow* host, rowan::Session::DriverFactory factory, QWidget* parent = nullptr);
    ~MetricsBoard() override;

    // The workspace's connection, again whenever it changes: Safe Mode, read-only,
    // the database. Sessions opened on what changed open again on their next run.
    void setConnection(const rowan::ConnectParams& params);
    // Safe Mode's question, for a query that writes, with the level and password of
    // the connection it runs on: the workspace's, or a Connection object's.
    ConfirmSheet* confirm() const { return confirm_; }
    // An Importer object opens the workspace's import wizard.
    void setImporter(std::function<void(const QString& format, const QString& table)> importer) { importer_ = std::move(importer); }
    // Where an Exporter object writes; tests put their own in.
    static std::function<QString(const QString& suggested, const QString& format)>& exportChooser();

    // Boards.
    void showBoard(const QString& id);
    QString currentId() const { return boardId_; }
    rowan::metrics::Board* board();
    QString newBoard(const QString& name = {});
    void renameBoard(const QString& id, const QString& name);
    QString duplicateBoard(const QString& id);
    void deleteBoard(const QString& id);
    void askDeleteBoard(const QString& id);  // Delete in the board list: asks, then deletes it
    bool exportBoard(const QString& id, const QString& path, QString* error = nullptr);
    QString importBoard(const QString& path, QString* error = nullptr);

    // Objects.
    QString addObject(rowan::metrics::Kind kind, const QPoint& at = {});
    // From a result's Chart tab: a chart of that query (Add to Metrics Board).
    QString addChart(const QString& label, const QString& sql, rowan::metrics::Kind kind, const QString& x, const QStringList& y);
    void removeObject(const QString& id);
    void askRemove(const QString& id);  // Delete from its menu or settings: asks, then removes it
    void link(const QString& from, const QString& to);
    void unlink(const QString& id);
    void edit(const QString& id);  // its settings
    void objectChanged(const QString& id);  // settings applied: rebuilt from them
    void objectMoved(const QString& id);    // moved or resized: what it shows stays

    // Running.
    void refresh(const QString& id, bool asked = true);
    void submit(const QString& id);  // a control sends its value or event along its links
    void setRunning(bool on);        // Status: refreshing on or off
    bool isRunningRefresh() const { return running_; }
    bool isLoading(const QString& id) const { return loading_.contains(id); }

    ObjectFrame* frame(const QString& id) const { return frames_.value(id); }
    BoardCanvas* canvas() const { return canvas_; }
    QListWidget* boardList() const { return list_; }
    uikit::SlidePanel* settings() const { return settings_; }
    QWidget* settingsForm() const { return settingsForm_; }
    uikit::IconButton* statusButton() const { return status_; }
    uikit::IconButton* lockButton() const { return lock_; }
    uikit::IconButton* gridButton() const { return grid_; }
    void setLocked(bool locked);
    void setGrid(bool grid);
    void showToggles();  // Lock and Grid checked while on
    QString lastError(const QString& id) const { return errors_.value(id); }

    // Frames call these while dragging.
    void startLink(const QString& from, const QPoint& at);
    void moveLink(const QPoint& at);
    void finishLink(const QPoint& at);

signals:
    void backRequested();  // Database: back to the workspace

public:
    // Middle-button drag anywhere on the canvas pans it, as in Figma.
    bool isPanning() const { return panning_; }
    QScrollArea* scrollArea() const { return scroll_; }

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void fitList();  // narrower, then hidden, when the board has little room
    void fillList();
    void rebuildCanvas();
    void showListMenu(const QPoint& pos);
    void showAddMenu();
    void tick();
    // Where an object's queries go: the workspace's connection, or the one a linked
    // Connection object names, with that connection's Safe Mode.
    struct Target {
        QString key;  // the workspace's, or profile id/database
        QString profileId, database;
        rowan::SafeMode mode = rowan::SafeMode::Silent;
        QString where;  // its name in Safe Mode's question
        bool missing = false;  // a Connection object's connection is no longer saved: nothing goes
    };
    Target targetFor(const QString& id, bool fresh);
    // Everything the board sends passes here, judged as it will be sent: values pasted
    // in, every statement in it. asked: the user did it just now; a write that isn't
    // never goes under Safe Mode.
    void guard(const QString& id, const Target& target, const QString& sql, bool asked, std::function<void()> send);
    void run(const QString& id, const Target& target, const rowan::metrics::Prepared& prepared, bool scheduled = false);
    // The saved connections, read once and kept for the clock's refreshes until one is saved.
    const QList<rowan::ConnectionProfile>& profiles(bool fresh);
    QList<rowan::ConnectionProfile> profiles_;
    bool profilesRead_ = false;
    quint64 profilesRevision_ = 0;
public:
    int profileReads() const { return profileReads_; }  // for tests: how often the file was read
private:
    int profileReads_ = 0;
    rowan::Session* sessionFor(const Target& target);
    void openOn(rowan::Session* session, const Target& target);
    void dropSession(const QString& key);  // its runs stop; the next one opens it again
    QHash<QString, rowan::ConnectionProfile> opened_;  // what each Connection object's session opened with
    QHash<int, QString> runKeys_;                      // run id to session key
    QHash<QString, rowan::metrics::Value> valuesFor(const QString& id) const;
    void exportFrom(const QString& id);
    void exportTo(const QString& id, const Target& target, const QString& path, const QString& format, const rowan::metrics::Prepared& prepared);
    void save();

    uikit::FramelessWindow* host_;
    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    QString boardId_;
    QListWidget* list_;
    QScrollArea* scroll_;
    BoardCanvas* canvas_;
    QLabel* empty_;
    uikit::IconButton* status_;
    uikit::IconButton* add_;
    uikit::IconButton* lock_;
    uikit::IconButton* grid_;
    uikit::IconButton* back_;
    QHash<QString, ObjectFrame*> frames_;
    QHash<QString, QPointer<rowan::Session>> sessions_;  // by connection and database
    QHash<int, QString> runs_;                            // run id to object
    QHash<QString, QDateTime> lastRun_;
    QSet<QString> loading_;
    QSet<QString> exporting_;
    QHash<QString, QString> errors_;
    QTimer* clock_;
    bool running_ = true;
    int nextRun_ = 1;
    QString linkFrom_;
    ConfirmSheet* confirm_;
    QHash<QString, QString> passwords_;  // by connection key, for Safe Mode's password
    std::function<void(const QString&, const QString&)> importer_;
    uikit::SlidePanel* settings_;
    QPointer<QWidget> settingsForm_;  // the one object's settings showing; replaced, not stacked
    QString editing_;
    bool panning_ = false;
    QPoint panFrom_;
};
