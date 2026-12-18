#pragma once

#include <QPointer>
#include <QWidget>

#include <memory>

#include "ServerTools.h"
#include "Session.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace uikit {
class SearchField;
}

// Search in Database, in the left sidebar: a value looked for in every
// column of every table, one table at a time on a connection of its own. Each table
// with matches is listed with how many rows match; clicking it opens the table
// filtered on Any column, so those are the rows it shows.
//
// It stays in the sidebar rather than a sheet on purpose: the results stay beside
// the table a hit opens, where a sheet would cover it. Open Anything is a floating panel.
class DatabaseSearch : public QWidget {
    Q_OBJECT
public:
    DatabaseSearch(rowan::Session::DriverFactory factory, QWidget* parent = nullptr);
    ~DatabaseSearch() override;

    void begin(const rowan::ConnectParams& params, std::shared_ptr<const rowan::Catalog> catalog);
    void start();
    void pause();   // stops the table being counted; Resume counts it again
    void resume();
    void stop();    // Done: lets go of the search and its connection

    struct Hit {
        rowan::TableRef table;
        qint64 rows = 0;
    };
    QList<Hit> hits() const { return hits_; }
    bool isRunning() const { return running_; }
    bool isPaused() const { return paused_; }
    int searched() const { return at_; }
    int total() const { return int(queue_.size()); }
    rowan::TableFilter filter() const;

    uikit::SearchField* valueField() const { return value_; }
    QComboBox* matchBox() const { return match_; }
    QCheckBox* matchCaseBox() const { return matchCase_; }
    QComboBox* scopeBox() const { return scope_; }
    QLineEdit* tablesField() const { return tables_; }
    QTreeWidget* results() const { return results_; }
    QPushButton* startButton() const { return start_; }
    QLabel* progressLabel() const { return progress_; }

signals:
    void openRequested(const rowan::TableRef& table, const rowan::TableFilter& filter);
    void doneRequested();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void next();
    void finish();
    void showHits();
    void updateButton();
    void ensureSession();
    QList<rowan::CatalogTable> scopeTables() const;
    void listed(std::shared_ptr<const rowan::Catalog> catalog);

    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    std::shared_ptr<const rowan::Catalog> catalog_;
    QPointer<rowan::Session> session_;
    QList<rowan::CatalogTable> queue_;
    QList<Hit> hits_;
    rowan::TableFilter runningFilter_;
    int at_ = 0;
    int skipped_ = 0;
    quint64 token_ = 0;
    bool running_ = false;
    bool paused_ = false;
    bool sessionOpen_ = false;
    bool listed_ = false;  // this search has its list of tables

    uikit::SearchField* value_;
    QComboBox* match_;
    QCheckBox* matchCase_;
    QComboBox* scope_;
    QLineEdit* tables_;
    QLabel* warning_;
    QPushButton* start_;
    QLabel* progress_;
    QTreeWidget* results_;
};
