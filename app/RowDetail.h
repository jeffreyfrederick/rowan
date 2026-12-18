#pragma once

#include <QList>
#include <QPlainTextEdit>
#include <QWidget>

#include <functional>

class QBoxLayout;
class QLabel;
class QMenu;
class QScrollArea;
class QVBoxLayout;

namespace uikit {
class IconButton;
class SearchField;
}

// One field's editor: a plain text field that grows with its text up to a few
// lines, commits when focus leaves (or Enter, on a short value), and Esc puts the
// value back. NULL shows as the grid's pill.
class FieldEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit FieldEditor(QWidget* parent = nullptr);
    // null: the value is SQL NULL, drawn as the pill while the field is empty.
    void setValue(const QString& text, const QString& placeholder, bool null = false);
    bool isChanged() const { return changed_; }
    bool showsNull() const { return null_ && toPlainText().isEmpty(); }
    QSize sizeHint() const override;
    // The field's value menu (NULL, DEFAULT, EMPTY…), filled when it opens. Its ⋯
    // button sits in header, at the end of the field's name, and shows while the
    // pointer is over hoverArea or the field has focus; Alt+Enter opens it, as in the grid.
    void setMenu(std::function<void(QMenu*)> fill, QBoxLayout* header, QWidget* hoverArea);
    // A pick from a few values, like a boolean: the menu is a pop-up inside the
    // field, its chevron always showing.
    void setChoice(bool choice);
    bool isChoice() const { return choice_; }
    // Timestamps and the like stay on one line rather than breaking at a space.
    void setSingleLine(bool single);
    uikit::IconButton* menuButton() const { return menuButton_; }
    void openMenu();

signals:
    void committed();

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void fitHeight();
    void placeButton();
    void updateButton();
    int oneLineHeight() const;
    uikit::IconButton* menuButton_ = nullptr;
    QBoxLayout* header_ = nullptr;
    QWidget* hoverArea_ = nullptr;
    std::function<void(QMenu*)> fill_;
    QString original_;
    bool changed_ = false;
    bool null_ = false;
    bool choice_ = false;
    bool menuOpen_ = false;
};

// The right sidebar's row detail for a table: a search over the fields, then each
// field's name, type and value, editable where the table is. With several rows
// picked, a field edits them all; values that differ say so instead.
class RowDetail : public QWidget {
    Q_OBJECT
public:
    struct Field {
        QString name;
        QString type;
        QString value;          // a null QString is NULL
        bool mixed = false;     // the picked rows disagree
        bool unset = false;     // a new row's cell left to the server
        QString placeholder;    // what an unset one will become
        bool editable = false;
        bool nullable = true;
        bool temporal = false;
        bool json = false;
        bool bytea = false;
        bool textual = true;    // '' is a value here, so EMPTY is offered
        bool boolean = false;   // true or false from a pop-up
    };

    explicit RowDetail(QWidget* parent = nullptr);

    // Keeps the search; an editor with focus keeps its text when it's the same field.
    void setFields(const QList<Field>& fields);
    int fieldCount() const { return int(fields_.size()); }
    FieldEditor* editor(int field) const;
    QString fieldName(int field) const { return fields_.value(field).name; }
    bool isFieldShown(int field) const;
    uikit::SearchField* search() const { return search_; }
    bool isEditing() const;  // an editor has typing not yet committed
    // The ⋯ menu's items for a field: NULL, DEFAULT, EMPTY, now(), PRETTY, MINIFY, Add a File…
    void fillQuickValues(QMenu* menu, int field);

    // JSON as JSON, for the editors and Quick Look.
    static QString pretty(const QString& json);  // empty when it isn't JSON
    static QString minified(const QString& json);

signals:
    // value is exact: a null QString for NULL, or one of sqlvalue's keywords.
    void edited(int field, const QString& value);

private:
    void filter();
    void commit(int field);

    struct Row {
        QWidget* widget = nullptr;
        QLabel* name = nullptr;
        FieldEditor* editor = nullptr;
    };
    uikit::SearchField* search_;
    QScrollArea* scroll_;
    QWidget* list_;
    QVBoxLayout* listLayout_;
    QLabel* none_;
    QList<Field> fields_;
    QList<Row> rows_;
};
