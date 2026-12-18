#pragma once

#include <QObject>

#include "TableFilter.h"

// How the filter bar starts, from Settings > Table.
class FilterOptions : public QObject {
    Q_OBJECT
public:
    enum class Column { PrimaryKey, AnyColumn, RawSql };
    enum class Visibility { Remember, AlwaysShow, AlwaysHide };

    static FilterOptions& instance();

    // Where a new filter row points.
    Column defaultColumn() const { return column_; }
    void setDefaultColumn(Column column);
    // = or Contains.
    rowan::FilterOp defaultOp() const { return op_; }
    void setDefaultOp(rowan::FilterOp op);
    // The column menu by name rather than table order.
    bool sortColumnsByName() const { return byName_; }
    void setSortColumnsByName(bool on);
    // Whether a table opens with its filter bar as it was left, open, or closed.
    Visibility visibility() const { return visibility_; }
    void setVisibility(Visibility visibility);

signals:
    void changed();

private:
    FilterOptions();
    Column column_ = Column::PrimaryKey;
    rowan::FilterOp op_ = rowan::FilterOp::Equal;
    bool byName_ = false;
    Visibility visibility_ = Visibility::Remember;
};
