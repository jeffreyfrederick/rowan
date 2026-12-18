#pragma once

#include <functional>
#include <optional>
#include <memory>

#include "SchemaChange.h"
#include "uikit/SlidePanel.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Where a column points: the table and its columns, and what a change or delete
// there does here. Opens from a foreign_key cell; saves into the draft.
class ForeignKeySheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit ForeignKeySheet(uikit::FramelessWindow* host);

    // key is the column's foreign key, or a new one starting on that column.
    // done gets the key to stage, or nullopt to delete it; it's not called on Cancel.
    void present(const rowan::TableRef& table, const rowan::ConstraintInfo& key, bool existing,
                 std::shared_ptr<const rowan::Catalog> catalog,
                 std::function<void(std::optional<rowan::ConstraintInfo>)> done);

    QLineEdit* columnsField() const { return columns_; }
    QComboBox* tableBox() const { return table_; }
    QComboBox* referencedBox() const { return referenced_; }
    QComboBox* onUpdateBox() const { return onUpdate_; }
    QComboBox* onDeleteBox() const { return onDelete_; }
    QLineEdit* nameField() const { return name_; }
    QPushButton* saveButton() const { return save_; }
    QPushButton* deleteButton() const { return delete_; }

private:
    void fillReferenced();
    void validate();

    rowan::TableRef table_ref_;
    std::shared_ptr<const rowan::Catalog> catalog_;
    std::function<void(std::optional<rowan::ConstraintInfo>)> done_;
    QLabel* title_;
    QLineEdit* name_;
    QLineEdit* columns_;
    QComboBox* table_;
    QComboBox* referenced_;
    QComboBox* onUpdate_;
    QComboBox* onDelete_;
    QPushButton* delete_;
    QPushButton* save_;
};
