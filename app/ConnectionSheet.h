#pragma once

#include <QHash>
#include <QPointer>

#include <functional>

#include "Session.h"
#include "uikit/SlidePanel.h"
#include "uikit/Theme.h"

class QComboBox;
class QPlainTextEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QAction;

namespace uikit {
class ColorSwatches;
class Switch;
class FormGroup;
}

// New and edit connection form. Slides down from the title bar.
class ConnectionSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    ConnectionSheet(rowan::Session::DriverFactory factory, uikit::FramelessWindow* host);

    void present(const rowan::ConnectionProfile& profile = {}, const QString& password = {},
                 const QString& keyPassword = {}, const QString& sshSecret = {});

    // What the form says right now.
    rowan::ConnectParams params() const;
    // Test's line beside the buttons as plain text, details included when shown.
    QString resultText() const;
    QLabel* resultNote() const { return resultNote_; }  // the quiet line under a result
    QLabel* resultLabel() const { return result_; }
    QScrollArea* body() const { return body_; }
    // The message under a field that's wrong, or empty.
    QString fieldError() const;
    QLineEdit* errorField() const { return errorField_; }
    // A word of warning beside Test, like an import that duplicates a connection.
    void showNote(const QString& text) { showResult(text, uikit::Token::Warning); }
    bool isTesting() const { return probe_ != nullptr; }
    // What lowering Safe Mode connects with: the saved server and the password typed.
    rowan::ConnectParams unlockCheck(const QString& typed) const;
    static bool sslVerifies(const QString& mode);
    static bool sslSendsClientCert(const QString& mode);

signals:
    void accepted(const rowan::ConnectParams& params);  // save, then connect
    void saved(const rowan::ConnectParams& params);     // save only, from Edit

private:
    QLineEdit* addFileRow(uikit::FormGroup* group, const QString& label, const QString& placeholder,
                          const QString& filter, QWidget** row);
    void updateSslRows();
    void updatePasswordRows();
    void updateSshRows();
    class TagsSheet* tags_ = nullptr;
    class ConfirmSheet* confirm_ = nullptr;  // trusting a new SSH host from Test
    QComboBox* sshPasswordMode_ = nullptr;
    rowan::PasswordMode passwordMode() const;
    void test();
    void cancelTest(const QString& message);
    void dropUnlockCheck();
    void showResult(const QString& text, uikit::Token token, const QString& details = {}, const QString& note = {});
    void renderResult();
    void showSslHint();
    void fillTags(const QString& select);
    void tagChosen();
    void showSafeModeHint();
    bool validate();
    QLabel* errorLabel(const QList<QLineEdit*>& fields);
    QLayout* withError(QLayout* controls, const QList<QLineEdit*>& fields);
    void showFieldError(QLineEdit* field, const QString& text);
    void clearFieldError();
    rowan::SafeMode safeMode() const;
    void setSafeMode(rowan::SafeMode mode);
    // Lowering a connection out of Safe Mode 1 or 2 takes its database password.
    bool lowersSafeMode() const;
    void unlockThen(std::function<void()> proceed);

    rowan::Session::DriverFactory factory_;
    rowan::ConnectionProfile editing_;
    QPointer<rowan::Session> probe_;        // a Test in flight
    QPointer<rowan::Session> unlockProbe_;  // checking the password to lower Safe Mode
    QHash<QLineEdit*, QLabel*> fieldErrors_;  // each checked field's message under it
    QPointer<QLineEdit> errorField_;          // the one that's wrong now
    QPointer<QWidget> ring_;                  // its red outline
    int testRun_ = 0;                       // bumped whenever a Test is let go
    QString presentedKeyPassword_;
    QString presentedSshSecret_;
    QString resultText_;
    QString resultDetails_;
    bool detailsShown_ = false;
    QLabel* sslHint_ = nullptr;
    QLabel* title_;
    QLineEdit* name_;
    QComboBox* tag_;
    int lastTag_ = 0;           // to go back to when New Tag is cancelled
    QComboBox* safeMode_;
    QLabel* safeModeHint_;
    uikit::Switch* readOnly_;
    QWidget* unlockRow_;
    QLineEdit* unlock_;          // the database password, to lower Safe Mode
    QString presentedPassword_;  // the stored one the form opened with
    QLineEdit* host_;
    QLineEdit* port_;
    QLineEdit* database_;
    QLineEdit* user_;
    QLineEdit* password_;
    QAction* reveal_;
    QComboBox* passwordMode_;
    QLineEdit* passwordCommand_;
    QLabel* passwordHint_;
    uikit::Switch* ssh_;
    QWidget* sshHostRow_;
    QLineEdit* sshHost_;
    QLineEdit* sshPort_;
    QWidget* sshUserRow_;
    QLineEdit* sshUser_;
    QWidget* sshAuthRow_;
    QComboBox* sshAuth_;
    QWidget* sshPasswordRow_;
    QLineEdit* sshPassword_;
    QLineEdit* sshKey_;
    QWidget* sshKeyRow_;
    QWidget* sshPassphraseRow_;
    QLineEdit* sshPassphrase_;
    QPlainTextEdit* bootstrap_;
    QComboBox* ssl_;
    bool sslChosen_ = false;  // picked by hand, so the host no longer sets it
    QLineEdit* rootCert_;
    QWidget* rootCertRow_;
    QLineEdit* clientCert_;
    QWidget* clientCertRow_;
    QLineEdit* clientKey_;
    QWidget* clientKeyRow_;
    QLineEdit* keyPassword_;
    QWidget* keyPasswordRow_;
    uikit::ColorSwatches* color_;

    QLabel* result_;
    QLabel* resultNote_;
    QLabel* details_;  // libpq's own words, on demand
    QScrollArea* body_ = nullptr;
    QPushButton* testButton_;
    QPushButton* connect_;
    QPushButton* save_;
    class QHBoxLayout* buttons_;
};
