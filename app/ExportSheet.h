#pragma once

#include <QPointer>

#include <functional>
#include <optional>

#include "Jobs.h"
#include "Session.h"
#include "tools/ExportJob.h"
#include "uikit/SlidePanel.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace uikit {
class SegmentedControl;
}

// The export wizard, as a sheet: tables and views checked across schemas,
// a format tab with its options, a file name built from patterns, and Export…,
// which asks for a folder. It runs on a connection of its own.
class ExportSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    using Format = rowan::exportjob::Format;
    enum class Rows { All, Filtered, Page };

    // The table tab it was opened from: its request as the grid reads it (filter,
    // every sort column, geometry as WKT), and the page showing.
    struct Current {
        rowan::PageRequest filtered;
        rowan::PageRequest page;
        bool hasFilter = false;
    };

    ExportSheet(uikit::FramelessWindow* host, rowan::Session::DriverFactory factory);

    // A query tab's results, for Export Result and Export Results from All
    // Tabs: the same formats, options and column choice. Each runs on the
    // tab's own connection, from the rows it has and the rest of its cursor, so
    // nothing is run a second time.
    struct ResultItem {
        int index = -1;  // the tab's own number for it
        QString label;   // "Query 1", or its -- name:
        QList<rowan::ColumnInfo> columns;
        QString into;    // SQL: the table its rows came from, when one did
    };
    void presentResults(const rowan::ConnectParams& params, const QList<ResultItem>& results, int current);
    bool isResultMode() const { return resultMode_; }
    // The workspace's word on each result, in order, after resultsRequested.
    void resultDone(bool ok, qint64 rows, const QString& error, bool cancelled = false);

    // items: every table and view in the database; checked: what starts checked.
    void present(const rowan::ConnectParams& params, const QList<rowan::TableInfo>& items, const QList<rowan::TableRef>& checked,
                 std::optional<Current> current = std::nullopt, Rows rows = Rows::All);
    // The folder files go in; tests put their own in.
    static std::function<QString(const QString& folder)>& folderChooser();
    // Where a connection's last export folder is kept in settings.
    static QString folderKey(const rowan::ConnectionProfile& profile);
    // Where the picker opens: the connection's folder, the last one used, the nearest
    // folder still there above either, then Documents.
    static QString startFolder(const QString& own, const QString& last);
    // Asked before files are replaced: the workspace's confirm sheet.
    void setConfirm(std::function<void(const QString& title, const QString& text, const QStringList& buttons,
                                       std::function<void(int)> done, int destructive)> confirm) {
        confirm_ = std::move(confirm);
    }

    void start();
    void cancel();
    // Export in Background: the sheet goes, the export carries on.
    void runInBackground();
    Job* job() const { return job_; }
    QPushButton* backgroundButton() const { return background_; }
    bool isRunning() const { return running_; }
    rowan::exportjob::Plan plan(const QString& folder) const;
    QString status() const;
    QString lastFolder() const { return lastFolder_; }

    uikit::SegmentedControl* format() const { return format_; }
    QTreeWidget* items() const { return items_; }
    QTreeWidgetItem* itemFor(const rowan::TableRef& table) const;
    void setChecked(const rowan::TableRef& table, bool on);
    QListWidget* columns() const { return columns_; }
    QComboBox* rows() const { return rows_; }
    QComboBox* delimiter() const { return delimiter_; }
    QComboBox* quote() const { return quote_; }
    QComboBox* lineBreak() const { return lineBreak_; }
    QComboBox* decimal() const { return decimal_; }
    QComboBox* encoding() const { return encoding_; }
    QCheckBox* nullAsEmpty() const { return nullAsEmpty_; }
    QCheckBox* flattenLineBreaks() const { return flatten_; }
    QCheckBox* header() const { return header_; }
    QCheckBox* byteOrderMark() const { return bom_; }
    QCheckBox* gzip() const { return gzip_; }
    QCheckBox* excelDatesAsText() const { return excelDatesAsText_; }
    QLineEdit* pattern() const { return pattern_; }
    QPushButton* exportButton() const { return export_; }
    QPushButton* showInFolder() const { return reveal_; }

signals:
    void finished(bool ok, const QString& message);
    // Results mode: export these results to these files, as the plan says.
    void resultsRequested(const rowan::exportjob::Plan& plan, const QList<int>& results, const QStringList& files);
    void resultsStopped();
    void stopped();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void fillItems(const QList<rowan::TableInfo>& items, const QList<rowan::TableRef>& checked);
    QList<QTreeWidgetItem*> checkedItems() const;
    void itemsChanged();
    void formatChanged();
    void showCustomize();
    void updateState();
    void begin(const QString& folder);
    void ended(const rowan::exportjob::Result& result);
    void remember() const;
    void restore();
    void setStatus(const QString& text, bool error = false);

    void fillResults(int current);
    // The files a plan writes: a file per result, SQL too, in results mode.
    QStringList outputsFor(const rowan::exportjob::Plan& plan) const;
    bool resultMode_ = false;
    QList<ResultItem> results_;
    rowan::exportjob::Result resultTally_;
    rowan::Session::DriverFactory factory_;
    QPointer<rowan::Session> session_;
    rowan::ConnectParams params_;
    std::optional<Current> current_;
    rowan::TableRef columnsOf_;  // the table the column list is for
    bool running_ = false;
    bool filling_ = false;
    bool reasonShown_ = false;
    int total_ = 0;
    QString lastFolder_;
    std::function<void(const QString&, const QString&, const QStringList&, std::function<void(int)>, int)> confirm_;

    QLabel* title_;
    QLabel* subtitle_;
    QTreeWidget* items_;
    QLabel* columnsLabel_;
    QListWidget* columns_;
    QLabel* rowsLabel_;
    QComboBox* rows_;
    uikit::SegmentedControl* format_;
    QStackedWidget* options_;
    QComboBox* delimiter_;
    QComboBox* quote_;
    QComboBox* lineBreak_;
    QComboBox* decimal_;
    QComboBox* encoding_;
    QCheckBox* nullAsEmpty_;
    QCheckBox* flatten_;
    QCheckBox* header_;
    QCheckBox* bom_;
    QCheckBox* excelHeader_;
    QCheckBox* excelDatesAsText_;
    QCheckBox* gzip_;
    QLineEdit* pattern_;
    QLabel* preview_;
    QProgressBar* progress_;
    QLabel* status_;
    QPushButton* reveal_;
    QPushButton* close_;
    QPushButton* background_;
    QPushButton* export_;
    QPointer<Job> job_;
};
