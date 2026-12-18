#pragma once

#include <QDate>
#include <QWidget>

class QLabel;

namespace uikit {
class IconButton;
}

// A month of days, drawn from the theme like the macOS date picker: the month and
// year with arrows, the weekday letters, then the days, the picked one in a circle.
// Arrows move the pick, Page Up and Down change month, Enter takes it.
class CalendarView : public QWidget {
    Q_OBJECT
public:
    explicit CalendarView(QWidget* parent = nullptr);

    QDate selectedDate() const { return selected_; }
    void setSelectedDate(const QDate& date);
    QDate shownMonth() const { return month_; }  // its first day
    void showMonth(const QDate& anyDay);
    // Where a day sits, for painting and for tests that click one.
    QRect dayRect(const QDate& date) const;

    QSize sizeHint() const override;

signals:
    void selectedChanged(const QDate& date);
    void activated(const QDate& date);  // double-click or Enter

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QDate firstShown() const;  // the grid's top-left day
    QDate dayAt(const QPoint& pos) const;
    int gridTop() const;
    void updateTitle();

    QDate selected_;
    QDate month_;
    QDate hovered_;
    QLabel* title_;
    uikit::IconButton* previous_;
    uikit::IconButton* next_;
};
