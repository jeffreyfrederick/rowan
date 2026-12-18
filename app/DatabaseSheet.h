#pragma once

#include <QStringList>

#include "FloatingPanel.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;

namespace uikit {
class SearchField;
}

// Ctrl+K: the connection's databases, to open in a workspace of their own or in
// place of the current one, and to create, rename or drop. A floating panel like
// Open Anything; its forms take the list's place inside it.
class DatabaseSheet : public FloatingPanel {
    Q_OBJECT
public:
    explicit DatabaseSheet(QWidget* host);

    void present(const QStringList& databases, const QString& current, bool canEdit);
    void close() { hidePanel(); }
    // A fresh list after a change; select picks a row in it.
    void setDatabases(const QStringList& databases, const QString& select = {});
    void showError(const QString& error);
    void setBusy(bool busy);
    // A form's work is done: back to the list.
    void showList();
    void beginNew();
    void beginRename(const QString& name);

    QListWidget* list() const { return list_; }
    uikit::SearchField* search() const { return search_; }
    QString selected() const;
    QString current() const { return current_; }
    bool showingForm() const;

signals:
    void openRequested(const QString& name, bool here);
    void createRequested(const QString& name, const QString& encoding, const QString& templateName,
                         const QString& collation);
    void renameRequested(const QString& from, const QString& to);
    void dropRequested(const QString& name);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    int cardHeight() const override;

private:
    void filter();
    void showMenu(const QPoint& pos);
    void open(bool here);
    void step(int delta);
    void submit();
    void updateButtons();
    void showPage(int page);

    QStackedWidget* pages_;
    uikit::SearchField* search_;
    QListWidget* list_;
    QPushButton* newButton_;
    QPushButton* openHere_;
    QPushButton* open_;
    QLabel* formTitle_;
    QLineEdit* name_;
    QWidget* templateRow_;
    QComboBox* template_;
    QWidget* encodingRow_;
    QComboBox* encoding_;
    QWidget* collationRow_;
    QLineEdit* collation_;
    QLabel* error_;
    QPushButton* submit_;
    QPushButton* back_;
    QStringList databases_;
    QString current_;
    QString renaming_;  // empty while creating
    bool canEdit_ = true;
};
