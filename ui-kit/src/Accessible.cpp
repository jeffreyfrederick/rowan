#include "Accessible.h"

#include <QAccessibleWidget>

#include "uikit/Breadcrumb.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Switch.h"

namespace uikit {
namespace {

// Read as a tab list whose value is the selected segment: "View, Structure".
class SegmentedAccessible : public QAccessibleWidget {
public:
    explicit SegmentedAccessible(QWidget* widget) : QAccessibleWidget(widget, QAccessible::PageTabList) {}

    QString text(QAccessible::Text t) const override {
        const auto* control = static_cast<const SegmentedControl*>(widget());
        if (t == QAccessible::Value) return control->currentText();
        if (t == QAccessible::Name && widget()->accessibleName().isEmpty()) return control->items().join(QStringLiteral(", "));
        return QAccessibleWidget::text(t);
    }
};

// The path, read in one go: "demo-db, public, orders".
class BreadcrumbAccessible : public QAccessibleWidget {
public:
    explicit BreadcrumbAccessible(QWidget* widget) : QAccessibleWidget(widget, QAccessible::StaticText) {}

    QString text(QAccessible::Text t) const override {
        if (t == QAccessible::Name && widget()->accessibleName().isEmpty())
            return static_cast<const Breadcrumb*>(widget())->parts().join(QStringLiteral(", "));
        return QAccessibleWidget::text(t);
    }
};

// A switch is a checkbox to assistive tech, and toggles like one.
class SwitchAccessible : public QAccessibleWidget {
public:
    explicit SwitchAccessible(QWidget* widget) : QAccessibleWidget(widget, QAccessible::CheckBox) {}

    QAccessible::State state() const override {
        QAccessible::State s = QAccessibleWidget::state();
        s.checkable = true;
        s.checked = static_cast<const Switch*>(widget())->isChecked();
        return s;
    }
    QStringList actionNames() const override { return QStringList(toggleAction()) + QAccessibleWidget::actionNames(); }
    void doAction(const QString& name) override {
        if (name == toggleAction()) static_cast<Switch*>(widget())->click();
        else QAccessibleWidget::doAction(name);
    }
};

QAccessibleInterface* factory(const QString& className, QObject* object) {
    if (!object || !object->isWidgetType()) return nullptr;
    auto* widget = static_cast<QWidget*>(object);
    if (className == QLatin1String("uikit::SegmentedControl")) return new SegmentedAccessible(widget);
    if (className == QLatin1String("uikit::Breadcrumb")) return new BreadcrumbAccessible(widget);
    if (className == QLatin1String("uikit::Switch")) return new SwitchAccessible(widget);
    return nullptr;
}

}  // namespace

void installAccessibility() { QAccessible::installFactory(factory); }

}  // namespace uikit
