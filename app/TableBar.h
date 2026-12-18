#pragma once

#include <QWidget>

class QLabel;
class QPushButton;

namespace uikit {
class IconButton;
class SegmentedControl;
class Spinner;
}

// A table tab's bottom bar: Data or Structure, the row tools, and what's loaded.
class TableBar : public QWidget {
    Q_OBJECT
public:
    explicit TableBar(QWidget* parent = nullptr);

    uikit::SegmentedControl* mode() const { return mode_; }
    uikit::IconButton* addRow() const { return addRow_; }
    uikit::IconButton* filters() const { return filters_; }
    uikit::IconButton* exportButton() const { return export_; }
    uikit::Spinner* spinner() const { return spinner_; }
    QLabel* info() const { return info_; }
    QPushButton* count() const { return count_; }
    uikit::IconButton* previousPage() const { return previous_; }
    uikit::IconButton* pageSettings() const { return page_; }
    uikit::IconButton* nextPage() const { return next_; }
    uikit::IconButton* moreButton() const { return more_; }
    bool isFolded() const;  // some of the bar is in the More menu
    // The view: 0 Data, 1 Structure, 2 Index, 3 Triggers, 4 DDL. Narrow, the switch
    // shows Data and Structure, and the other three are in More.
    void setView(int view);
    int view() const { return view_; }

signals:
    void viewActivated(int view);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

private:
    uikit::SegmentedControl* mode_;
    uikit::IconButton* addRow_;
    uikit::IconButton* filters_;
    uikit::IconButton* export_;
    uikit::Spinner* spinner_;
    QLabel* info_;
    QPushButton* count_;
    uikit::IconButton* previous_;
    uikit::IconButton* page_;
    uikit::IconButton* next_;
    // Narrow, as in a split pane: these fold into More, a group at a time.
    QWidget* tail_;
    QWidget* exportBox_;
    uikit::IconButton* more_;
    bool reflowing_ = false;
    bool segmentsFolded_ = false;
    int view_ = 0;
    qint64 lastShape_ = -1;  // width and what's showing, at the last reflow
    qint64 shape() const;
    void reflow();
    void showMore();
};
