#pragma once

#include <QList>
#include <QWidget>

#include "StatementLog.h"

class ConsoleView;
class QPlainTextEdit;
class SqlHighlight;

namespace uikit {
class EmptyState;
class IconButton;
class SegmentedControl;
}

// The bottom panel: every statement this workspace sends, background ones too,
// newest last. Keeps the latest entries; very long statements are cut short.
class ConsoleLog : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMaxEntries = 1000;
    static constexpr int kMaxShown = 2000;  // characters of one statement

    // The filter: All queries, Data queries only, Meta queries only.
    // Remembered for every console; All to start with.
    enum class Filter { All, Data, Meta };

    explicit ConsoleLog(QWidget* parent = nullptr);

    // Entries from other connections and databases are left out.
    void setSource(const QString& source);
    void append(const rowan::StatementLog::Entry& entry);
    void clear();
    int entryCount() const;  // lines shown, after the filter
    QString text() const;  // each line with its time
    QPlainTextEdit* view() const;
    int timeColumnWidth() const;  // the times' column at the left, which doesn't scroll
    bool isHighlighting() const;
    void setHighlighting(bool on);
    Filter filter() const { return filter_; }
    void setFilter(Filter filter);
    uikit::SegmentedControl* filterControl() const { return filterControl_; }

    // The line one statement takes in the log, its time first.
    static QString line(const rowan::StatementLog::Entry& entry);
    // The statement alone, as it shows beside its time.
    static QString statement(const rowan::StatementLog::Entry& entry);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool shows(const rowan::StatementLog::Entry& entry) const;
    void appendLine(const rowan::StatementLog::Entry& entry);
    QString source_;
    QList<rowan::StatementLog::Entry> entries_;  // this source's latest, whatever the filter
    Filter filter_ = Filter::All;
    ConsoleView* view_;
    SqlHighlight* highlight_;
    uikit::EmptyState* empty_;
    void showEmpty();  // the guidance while nothing is logged, the log once something is
    uikit::IconButton* highlightButton_;
    uikit::SegmentedControl* filterControl_;
};
