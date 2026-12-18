#pragma once

#include <QLineEdit>
#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <functional>

#include "LocalStore.h"
#include "Types.h"
#include "uikit/SlidePanel.h"

class QCheckBox;
class QVBoxLayout;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

namespace uikit {
class SearchField;
}

// Checkboxes under a sheet's question: CASCADE, RESTART IDENTITY, with data.
class SheetOptions : public QWidget {
    Q_OBJECT
public:
    explicit SheetOptions(QWidget* parent);
    // labels with their starting state; an empty list hides the row.
    void set(const QList<std::pair<QString, bool>>& options);
    bool checked(int option) const;
    QCheckBox* box(int option) const { return boxes_.value(option); }

private:
    QList<QCheckBox*> boxes_;
};

// A button that destroys something (Delete, Drop, Kill, Discard…): its label in
// the danger color, and never the default, so Enter can't press it by accident.
void markDestructive(QPushButton* button);

// A question with a row of buttons. The last button is the primary one, unless
// it's destructive: then the safe choice is, as in a macOS alert.
class ConfirmSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit ConfirmSheet(uikit::FramelessWindow* host);

    // choice is the button's index, or -1 when dismissed with Esc. destructive, when
    // given, is the index of the button that destroys something: it's drawn in the
    // danger style and isn't the default. Enter picks the last button that isn't
    // destructive, the safe choice (Cancel, Keep Open, Review), unless the keyboard
    // has put focus on another.
    void ask(const QString& title, const QString& text, const QStringList& buttons,
             std::function<void(int choice)> done, int destructive = -1);
    // As ask, but the primary button waits until typed is typed exactly; Enter in
    // the field then presses it, since typing the name is the confirmation.
    void askTyped(const QString& title, const QString& text, const QString& typed, const QStringList& buttons,
                  std::function<void(int choice)> done, int destructive = -1);
    // As ask, with a password field: the primary button checks it and stays open when
    // it's wrong, saying so. Safe Mode asks this way.
    void askSecret(const QString& title, const QString& text, std::function<bool(const QString&)> check,
                   const QString& wrong, const QStringList& buttons, std::function<void(int choice)> done);
    // Safe Mode 1 and 2's proof for the connection called name: its database password,
    // or, when it signs in without one (trust or a certificate), its name typed. lead
    // comes first; purpose finishes "Enter its database password to …".
    void askSafeMode(const QString& title, const QString& lead, const QString& name, rowan::SafeMode mode,
                     const QString& password, const QString& purpose, const QStringList& buttons,
                     std::function<void(int choice)> done);
    QLineEdit* typedField() const { return typed_; }
    QLabel* errorLabel() const { return error_; }
    QString titleText() const;  // what the question asks, as shown
    // Checkboxes for the next question; read them in done.
    void setOptions(const QList<std::pair<QString, bool>>& options) { pendingOptions_ = options; }
    SheetOptions* options() const { return options_; }
    // What Enter presses, and the question's buttons in order.
    QPushButton* defaultButton() const { return default_; }
    QList<QPushButton*> buttons() const { return buttons_; }

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void finish(int choice);
    void replaceDone(std::function<void(int)> done);
    SheetOptions* options_;
    QList<std::pair<QString, bool>> pendingOptions_;
    void build(const QString& title, const QString& text, const QStringList& buttons, int destructive = -1);

    QLabel* title_;
    QLabel* text_;
    QPointer<QLineEdit> typed_;  // finish can run while the sheet is being destroyed
    QLabel* error_;
    QString expected_;
    std::function<bool(const QString&)> check_;
    QPushButton* primary_ = nullptr;  // the last button, which answers yes
    QPushButton* default_ = nullptr;  // what Enter presses
    QList<QPushButton*> buttons_;
    QWidget* buttonRow_;
    std::function<void(int)> done_;
};

// One line to type, under a question: a password, a name, a URL.
class PromptSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit PromptSheet(uikit::FramelessWindow* host);

    // done(true, text) for the primary button, done(false, {}) for Cancel or Esc.
    void ask(const QString& title, const QString& text, const QString& placeholder, const QString& value, bool secret,
             const QString& accept, std::function<void(bool accepted, const QString& text)> done, bool allowEmpty = false);
    QLineEdit* field() const { return field_; }
    QPushButton* acceptButton() const { return accept_; }
    void setOptions(const QList<std::pair<QString, bool>>& options) { pendingOptions_ = options; }
    SheetOptions* options() const { return options_; }

private:
    void finish(bool accepted);
    SheetOptions* options_;
    QList<std::pair<QString, bool>> pendingOptions_;

    QLabel* title_;
    QLabel* text_;
    QLineEdit* field_;
    QPushButton* accept_;
    bool allowEmpty_ = false;
    std::function<void(bool, const QString&)> done_;
};

// Query parameters: a value for each before the run, in a
// Variables window. Values last given on the connection come back filled in.
class VariablesSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit VariablesSheet(uikit::FramelessWindow* host);

    // done only on Apply, with each name's value as typed.
    void present(const QString& connection, const QStringList& names,
                 std::function<void(const QHash<QString, QString>& values)> done);
    QList<QLineEdit*> fields() const { return fields_; }
    QPushButton* applyButton() const { return apply_; }
    QPushButton* cleanupButton() const { return cleanup_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void apply();
    void updateCleanup();
    QWidget* content_;
    QVBoxLayout* rows_;
    QWidget* group_ = nullptr;
    QList<QLineEdit*> fields_;
    QStringList names_;
    QString connection_;
    QPushButton* apply_;
    QPushButton* cleanup_;
    std::function<void(const QHash<QString, QString>&)> done_;
};

// Names a query and says where it lives.
class SaveQuerySheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit SaveQuerySheet(uikit::FramelessWindow* host);

    void present(const QString& name);

signals:
    void accepted(const QString& name, const QString& folder, const QStringList& keywords, bool everyConnection);

private:
    QLineEdit* name_;
    QLineEdit* folder_;
    QLineEdit* keywords_;
    QCheckBox* global_;
};

// A saved query's name, folder, keywords and text, in one
// edit window. New Query and Edit/Rename both use it. Ctrl+S saves here, never commits.
class QueryEditSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit QueryEditSheet(uikit::FramelessWindow* host);

    using Done = std::function<void(const QString& name, const QString& folder, const QStringList& keywords,
                                    const QString& sql)>;
    void present(const QString& title, const QString& name, const QString& folder, const QStringList& folders,
                 const QStringList& keywords, const QString& sql, Done done);
    QLineEdit* nameField() const { return name_; }
    QComboBox* folderField() const { return folder_; }
    QLineEdit* keywordsField() const { return keywords_; }
    class SqlEditor* editor() const { return editor_; }
    QPushButton* saveButton() const { return save_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void save();
    QLabel* title_;
    QLineEdit* name_;
    QComboBox* folder_;
    QLineEdit* keywords_;
    class SqlEditor* editor_;
    QPushButton* save_;
    Done done_;
};

// Keywords as typed: commas or spaces between them.
QStringList splitKeywords(const QString& text);

// Everything that ran on this connection, searchable.
class HistorySheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    HistorySheet(rowan::LocalStore* store, uikit::FramelessWindow* host);

    void present(const QString& connection);

signals:
    void chosen(const QString& sql);

private:
    void search();

    rowan::LocalStore* store_;
    QString connection_;
    uikit::SearchField* field_;
    QListWidget* list_;
    QTimer* debounce_;
};

// Sort Multiple Columns: one row per column, each ascending or descending.
class SortSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit SortSheet(uikit::FramelessWindow* host);

    void present(const QStringList& columns, const QList<rowan::SortKey>& sorts,
                 std::function<void(const QList<rowan::SortKey>&)> apply);
    QList<rowan::SortKey> sorts() const;
    int rowCount() const { return int(rows_.size()); }
    void addRow(const rowan::SortKey& key = {});
    void removeRow(int row);
    QPushButton* applyButton() const { return apply_; }
    QComboBox* columnBox(int row) const { return rows_.value(row).column; }
    QComboBox* directionBox(int row) const { return rows_.value(row).direction; }

private:
    struct Row {
        QWidget* widget = nullptr;
        QComboBox* column = nullptr;
        QComboBox* direction = nullptr;
    };
    QStringList columns_;
    QList<Row> rows_;
    QVBoxLayout* rowsLayout_;
    QPushButton* apply_;
    std::function<void(const QList<rowan::SortKey>&)> done_;
};
