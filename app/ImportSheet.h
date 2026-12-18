#pragma once

#include <QPointer>

#include <functional>

#include "Jobs.h"
#include "Session.h"
#include "tools/Backup.h"
#include "tools/Import.h"
#include "uikit/SlidePanel.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class SqlEditor;

// The import wizards, as a sheet over the workspace: a CSV or JSON file's
// options, its table and how columns match, a preview of the first rows; or an
// SQL dump's first characters. It runs on a connection of its own, so the
// workspace stays free while a big file goes in.
class ImportSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    using Kind = rowan::import::Kind;

    ImportSheet(uikit::FramelessWindow* host, rowan::Session::DriverFactory factory);

    // The file picked for kind, with the database's tables to choose from; target
    // is the table it was opened on, if any.
    void present(Kind kind, const QString& path, const rowan::ConnectParams& params, const QList<rowan::TableRef>& tables,
                 const QString& schema, const rowan::TableRef& target = {});
    // The file to import; tests put their own in.
    static std::function<QString(Kind kind, const QString& folder)>& fileChooser();
    // Asked before the import starts, with the statements it will send: Safe Mode.
    void setGuard(std::function<void(const QStringList& statements, std::function<void()> proceed)> guard) {
        guard_ = std::move(guard);
    }

    void start();
    void cancel();
    // Import in Background: the sheet goes, the import carries on,
    // and Notifications follows it.
    void runInBackground();
    Job* job() const { return job_; }
    QPushButton* backgroundButton() const { return background_; }
    bool isRunning() const { return running_; }
    bool isReady() const;  // the preview and the table's columns are in
    rowan::import::Request request() const;
    QString status() const;

    Kind kind() const { return kind_; }
    QComboBox* delimiter() const { return delimiter_; }
    QComboBox* quote() const { return quote_; }
    QComboBox* encoding() const { return encoding_; }
    QCheckBox* header() const { return header_; }
    QCheckBox* ignoreExtraFields() const { return extra_; }
    QComboBox* table() const { return table_; }
    QLineEdit* newTableName() const { return newName_; }
    QComboBox* matching() const { return matching_; }
    QCheckBox* ignoreCase() const { return ignoreCase_; }
    QComboBox* insertOption() const { return option_; }
    QCheckBox* oneTransaction() const { return transaction_; }
    QTableWidget* grid() const { return grid_; }
    QComboBox* mappingFor(int column) const;  // the choice above a file column
    SqlEditor* sqlPreview() const { return sqlPreview_; }
    QPushButton* importButton() const { return import_; }

signals:
    void ready();
    void finished(bool ok, const QString& message, const rowan::TableRef& table);
    void stopped();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void loadPreview();
    void showPreview(const rowan::import::Preview& preview);
    void tablePicked();
    void remap();
    void updateState();
    void begin();
    void ended(const rowan::import::Result& result);
    bool isNewTable() const;
    void setStatus(const QString& text, bool error = false);
    void showRow(QWidget* w, bool on);

    rowan::Session::DriverFactory factory_;
    QPointer<rowan::Session> session_;
    rowan::ConnectParams params_;
    Kind kind_ = Kind::Csv;
    QString path_;
    QString schema_;
    QList<rowan::TableRef> tables_;
    rowan::import::Preview preview_;
    bool previewing_ = false;
    bool sniff_ = false;  // the delimiter is still the file's to say
    int previewToken_ = 0;
    QStringList tableColumns_;
    QStringList key_;
    bool structureLoading_ = false;
    bool running_ = false;
    bool filling_ = false;
    bool reasonShown_ = false;  // the status says why Import is off
    rowan::backup::Archive archive_ = rowan::backup::Archive::PlainSql;  // a gzipped or pg_dump file isn't SQL
    std::function<void(const QStringList&, std::function<void()>)> guard_;

    QFormLayout* fileForm_;
    QFormLayout* tableForm_;
    QLabel* title_;
    QLabel* file_;
    QStackedWidget* pages_;
    QComboBox* delimiter_;
    QComboBox* quote_;
    QComboBox* encoding_;
    QCheckBox* header_;
    QCheckBox* extra_;
    QComboBox* table_;
    QLineEdit* newName_;
    QComboBox* types_;
    QComboBox* matching_;
    QCheckBox* ignoreCase_;
    QComboBox* option_;
    QCheckBox* transaction_;
    QTableWidget* grid_;
    SqlEditor* sqlPreview_;
    QList<QWidget*> rowOnly_;  // shown for CSV and JSON
    QList<QWidget*> csvOnly_;
    QList<QWidget*> existingOnly_;
    QList<QWidget*> newOnly_;
    QProgressBar* progress_;
    QLabel* status_;
    QPushButton* close_;
    QPushButton* background_;
    QPushButton* import_;
    QPointer<Job> job_;
};
