#pragma once

#include <QHash>
#include <QPointer>

#include <functional>
#include <memory>

#include "Roles.h"
#include "Session.h"
#include "uikit/SlidePanel.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace uikit {
class SegmentedControl;
class Switch;
}

// User Management: the server's roles on the left; General, Global
// Privileges and Table Privileges on the right. Every change is staged, role by role,
// and Apply sends them all in one transaction, through Safe Mode, on a connection of
// its own. A new password goes as Postgres's SCRAM verifier, never as itself.
class UserManagement : public uikit::SlidePanel {
    Q_OBJECT
public:
    UserManagement(rowan::Session::DriverFactory factory, uikit::FramelessWindow* host);

    void present(const rowan::ConnectParams& params, std::shared_ptr<const rowan::Catalog> catalog);

    using Guard = std::function<void(const QStringList& statements, std::function<void()> proceed)>;
    void setGuard(Guard guard) { guard_ = std::move(guard); }

    // The statements Apply would send now.
    QStringList pendingStatements() const;
    void apply();
    void newRole();
    void deleteSelected();
    void reload();

    QListWidget* roleList() const { return roles_; }
    uikit::SegmentedControl* tabs() const { return tabs_; }
    QLineEdit* nameField() const { return name_; }
    QLineEdit* passwordField() const { return password_; }
    QCheckBox* privilegeBox(const QString& attribute) const;  // "CREATEDB", "SUPERUSER", …
    QComboBox* schemaBox() const { return schema_; }
    QComboBox* tableBox() const { return table_; }
    QComboBox* columnBox() const { return column_; }
    QListWidget* availableList() const { return available_; }
    QListWidget* grantedList() const { return granted_; }
    QListWidget* memberOfList() const { return memberOf_; }
    void grantSelected();
    void revokeSelected();
    QPushButton* applyButton() const { return apply_; }
    bool isLoading() const { return loading_; }
    QString errorText() const;

signals:
    void applied(const QStringList& statements);  // after the server took them

private:
    struct Entry {
        QString key;  // the name it loaded with, or "+n" for a new one
        rowan::roles::Draft draft;
        bool grantsLoaded = false;
    };
    Entry* current();
    void select(const QString& key);
    void showRole();
    void readForm();
    void fillTables();
    void fillColumns();
    void showGrants();
    rowan::roles::Object currentObject() const;
    void loadGrants(Entry* entry);
    void refreshList();
    void updatePreview();
    void showError(const QString& error);
    void ensureSession();
    void showMenu(const QPoint& pos);

    rowan::Session::DriverFactory factory_;
    rowan::ConnectParams params_;
    std::shared_ptr<const rowan::Catalog> catalog_;
    QPointer<rowan::Session> session_;
    Guard guard_;
    QList<Entry> entries_;
    QString currentKey_;
    QHash<int, QString> grantRuns_;  // run id → the entry it loads grants for
    int runs_ = 0;
    int listRun_ = -1;
    int newCount_ = 0;
    bool loading_ = false;
    bool filling_ = false;  // the form is being filled, not edited

    QListWidget* roles_;
    uikit::SegmentedControl* tabs_;
    QStackedWidget* pages_;
    QLineEdit* name_;
    QLineEdit* password_;
    QLineEdit* validUntil_;
    QSpinBox* connections_;
    uikit::Switch* canLogin_;
    QListWidget* memberOf_;
    QHash<QString, QCheckBox*> attributes_;
    QComboBox* schema_;
    QComboBox* table_;
    QComboBox* column_;
    QListWidget* available_;
    QListWidget* granted_;
    QLabel* error_;
    uikit::Switch* showSql_;
    QPlainTextEdit* sql_;
    QPushButton* apply_;
};
