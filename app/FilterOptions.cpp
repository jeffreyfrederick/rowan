#include "FilterOptions.h"

#include <QSettings>

namespace {

const QString kColumnKey = QStringLiteral("filters/defaultColumn");
const QString kOpKey = QStringLiteral("filters/defaultOperator");
const QString kByNameKey = QStringLiteral("filters/sortColumnsByName");
const QString kVisibilityKey = QStringLiteral("filters/visibility");

}  // namespace

FilterOptions& FilterOptions::instance() {
    static FilterOptions options;
    return options;
}

FilterOptions::FilterOptions() {
    QSettings settings;
    column_ = Column(qBound(0, settings.value(kColumnKey, 0).toInt(), int(Column::RawSql)));
    op_ = rowan::filterop::fromKey(settings.value(kOpKey).toString(), rowan::FilterOp::Equal);
    if (op_ != rowan::FilterOp::Contains) op_ = rowan::FilterOp::Equal;
    byName_ = settings.value(kByNameKey, false).toBool();
    visibility_ = Visibility(qBound(0, settings.value(kVisibilityKey, 0).toInt(), int(Visibility::AlwaysHide)));
}

void FilterOptions::setDefaultColumn(Column column) {
    if (column == column_) return;
    column_ = column;
    QSettings().setValue(kColumnKey, int(column));
    emit changed();
}

void FilterOptions::setDefaultOp(rowan::FilterOp op) {
    if (op == op_ || (op != rowan::FilterOp::Equal && op != rowan::FilterOp::Contains)) return;
    op_ = op;
    QSettings().setValue(kOpKey, rowan::filterop::key(op));
    emit changed();
}

void FilterOptions::setSortColumnsByName(bool on) {
    if (on == byName_) return;
    byName_ = on;
    QSettings().setValue(kByNameKey, on);
    emit changed();
}

void FilterOptions::setVisibility(Visibility visibility) {
    if (visibility == visibility_) return;
    visibility_ = visibility;
    QSettings().setValue(kVisibilityKey, int(visibility));
    emit changed();
}
