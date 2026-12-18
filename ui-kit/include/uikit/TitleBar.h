#pragma once

#include <QStringList>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QMenu;

namespace uikit {

class Breadcrumb;
class IconButton;
class WindowDots;

// The unified 52 px bar: menu, breadcrumb, center slot, actions, window dots.
class TitleBar : public QWidget {
    Q_OBJECT
public:
    explicit TitleBar(QWidget* parent = nullptr);

    WindowDots* dots() const { return dots_; }

    // The app's name. Windows has no global menu bar, so this stays visible.
    void setWordmark(const QString& name);
    // links[i] makes segment i clickable; clicks arrive as breadcrumbClicked(i).
    void setBreadcrumb(const QStringList& parts, const QList<bool>& links = {});
    Breadcrumb* breadcrumb() const { return breadcrumb_; }
    void setAppMenu(QMenu* menu);
    void showAppMenu();
    void setCenterWidget(QWidget* widget);
    void addAction(QWidget* widget);
    // Left side, after the menu button: a toolbar's leading group.
    void addLeadingAction(QWidget* widget);
    // Hides the breadcrumb and the actions, for a surface like Settings that
    // covers the content they act on. The center control and the dots stay.
    void setQuiet(bool quiet);
    bool isQuiet() const { return quiet_; }

    // True when a press at this title-bar position should drag the window.
    bool isCaption(const QPoint& pos) const;

signals:
    void breadcrumbClicked(int index);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void placeCenter();
    void relayout();

    QHBoxLayout* layout_;
    QHBoxLayout* actions_;
    QWidget* center_ = nullptr;
    IconButton* menuButton_;
    QLabel* wordmark_;
    Breadcrumb* breadcrumb_;
    QWidget* actionsHost_;  // holds the actions, so they hide as one
    QHBoxLayout* leading_;
    QWidget* leadingHost_;
    bool quiet_ = false;
    WindowDots* dots_;
    QMenu* menu_ = nullptr;
    bool placing_ = false;  // placing resizes the filter, which asks to place again
};

}  // namespace uikit
