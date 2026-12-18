#include "ConnectionSheet.h"
#include "PathField.h"
#include "SafetyOptions.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QAction>
#include <QRegularExpressionValidator>
#include <QPlainTextEdit>
#include <QVBoxLayout>

#include "ConnectionSecurity.h"
#include "ConnectionTags.h"
#include "TagsSheet.h"
#include "PasswordSource.h"
#include "Security.h"
#include "uikit/ColorSwatches.h"
#include "SqlEditor.h"
#include "uikit/Icons.h"
#include "uikit/Switch.h"
#include "uikit/Theme.h"
#include "HostKeyPrompt.h"
#include "QuerySheets.h"
#include "tunnel/SshTunnel.h"

using rowan::ConnectParams;
using rowan::Session;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kPortWidth = 96;
constexpr int kMaxPort = 65535;
constexpr int kDefaultPort = 5432;
constexpr int kDefaultSshPort = 22;
constexpr int kBootstrapLines = 3;
constexpr int kSheetWidth = 600;  // room for Test's result between Test and the buttons
constexpr int kMaxLabelLength = 24;  // a word or two; it has to fit on the color strip
const QString kManageTags = QStringLiteral("\x01tags");  // Add/Remove Tags…'s data, never a tag's name

QString secretStoreName() {
#ifdef Q_OS_MACOS
    return QObject::tr("Stored in your Keychain");
#else
    return QObject::tr("Stored in Windows Credential Manager");
#endif
}

// Digits only; the range is checked on Test and Connect, so Enter still reaches the form.
QValidator* portValidator(QObject* parent) {
    return new QRegularExpressionValidator(QRegularExpression(QStringLiteral("\\d{0,5}")), parent);
}

// Empty is the default; otherwise 1 to 65535.
bool portOk(const QString& text) {
    if (text.trimmed().isEmpty()) return true;
    bool ok = false;
    const int port = text.trimmed().toInt(&ok);
    return ok && port >= 1 && port <= kMaxPort;
}

// A 1 px danger ring over a field that's wrong, on the field's own outline.
class ErrorRing : public QWidget {
public:
    explicit ErrorRing(QWidget* field) : QWidget(field) {
        setObjectName(QStringLiteral("fieldErrorRing"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(field->rect());
        field->installEventFilter(this);
        show();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
        return QWidget::eventFilter(watched, event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(uikit::color(Token::Danger), metric::hairline));
        p.setBrush(Qt::NoBrush);
        const QRectF body = QRectF(rect().adjusted(metric::focusInset, metric::focusInset, -metric::focusInset, -metric::focusInset))
                                .adjusted(0.5, 0.5, -0.5, -0.5);
        p.drawRoundedRect(body, metric::radiusControl, metric::radiusControl);
    }
};

}  // namespace

ConnectionSheet::ConnectionSheet(Session::DriverFactory factory, uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host), factory_(std::move(factory)) {
    setSheetWidth(kSheetWidth);
    auto* content = new QWidget(this);
    auto* outer = new QVBoxLayout(content);
    outer->setContentsMargins(0, metric::sheetMarginY, 0, metric::sheetMarginY);
    outer->setSpacing(metric::sheetSpacing);

    auto* form = new QWidget;
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(metric::sheetMarginX, 0, metric::sheetMarginX, 0);
    layout->setSpacing(metric::s8);

    title_ = new QLabel(content);
    title_->setFont(uikit::font(FontRole::Title));
    // Above the part that scrolls, so it never scrolls out of view.
    title_->setContentsMargins(metric::sheetMarginX, 0, metric::sheetMarginX, 0);
    outer->addWidget(title_);

    name_ = new QLineEdit(content);
    name_->setObjectName(QStringLiteral("connectionName"));
    host_ = new QLineEdit(content);
    // A plain number: nobody steps a port up and down.
    port_ = new QLineEdit(content);
    port_->setObjectName(QStringLiteral("port"));
    port_->setAccessibleName(tr("Port"));
    port_->setValidator(portValidator(port_));
    port_->setPlaceholderText(QString::number(kDefaultPort));
    port_->setFixedWidth(kPortWidth);
    database_ = new QLineEdit(content);
    user_ = new QLineEdit(content);
    password_ = new QLineEdit(content);
    password_->setObjectName(QStringLiteral("password"));
    password_->setEchoMode(QLineEdit::Password);
    reveal_ = password_->addAction(QIcon(), QLineEdit::TrailingPosition);
    reveal_->setObjectName(QStringLiteral("revealPassword"));
    const auto showReveal = [this] {
        const bool shown = password_->echoMode() == QLineEdit::Normal;
        reveal_->setIcon(uikit::icons::icon(shown ? QStringLiteral("eye-off") : QStringLiteral("eye"),
                                            uikit::color(Token::TextSecondary)));
        reveal_->setToolTip(shown ? tr("Hide Password") : tr("Show Password"));
    };
    showReveal();
    connect(reveal_, &QAction::triggered, this, [this, showReveal] {
        password_->setEchoMode(password_->echoMode() == QLineEdit::Password ? QLineEdit::Normal : QLineEdit::Password);
        showReveal();
    });
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, showReveal);
    // Where the password comes from: the keychain, a prompt, nowhere, or a command.
    passwordMode_ = new QComboBox(content);
    passwordMode_->setObjectName(QStringLiteral("passwordMode"));
    passwordMode_->setAccessibleName(tr("Password source"));
    passwordMode_->addItem(tr("Store in Keychain"), int(rowan::PasswordMode::Keychain));
    passwordMode_->addItem(tr("Ask Every Time"), int(rowan::PasswordMode::Ask));
    passwordMode_->addItem(tr("No Password"), int(rowan::PasswordMode::None));
    passwordMode_->addItem(tr("Command Line"), int(rowan::PasswordMode::Command));
    passwordCommand_ = new QLineEdit(content);
    passwordCommand_->setObjectName(QStringLiteral("passwordCommand"));
    passwordCommand_->setPlaceholderText(tr("aws rds generate-db-auth-token …"));
    passwordCommand_->hide();
    passwordHint_ = new QLabel(secretStoreName(), content);
    passwordHint_->setObjectName(QStringLiteral("passwordHint"));
    passwordHint_->setProperty("role", "secondary");
    passwordHint_->setFont(uikit::font(FontRole::Status));
    passwordHint_->setWordWrap(true);
    passwordHint_->setContentsMargins(metric::focusInset, 0, 0, 0);  // under the field's edge, not its ring
    auto* passwordFields = new QHBoxLayout;
    passwordFields->setSpacing(metric::s4);
    passwordFields->addWidget(password_, 1);
    passwordFields->addWidget(passwordCommand_, 1);
    passwordFields->addWidget(passwordMode_);
    auto* passwordBox = new QVBoxLayout;
    passwordBox->setContentsMargins(0, 0, 0, 0);
    passwordBox->setSpacing(metric::s4);
    passwordBox->addLayout(passwordFields);
    passwordBox->addWidget(errorLabel({passwordCommand_}));
    passwordBox->addWidget(passwordHint_);
    connect(passwordMode_, &QComboBox::currentIndexChanged, this, &ConnectionSheet::updatePasswordRows);
    ssl_ = new QComboBox(content);
    // libpq's sslmodes, least to most careful.
    for (const auto& [label, mode] : {std::pair{tr("Disabled"), "disable"}, std::pair{tr("Allowed"), "allow"},
                                      std::pair{tr("Preferred"), "prefer"}, std::pair{tr("Required"), "require"},
                                      std::pair{tr("Verify CA"), "verify-ca"}, std::pair{tr("Verify Full"), "verify-full"}})
        ssl_->addItem(label, QString::fromLatin1(mode));
    sslHint_ = new QLabel(content);
    sslHint_->setObjectName(QStringLiteral("sslHint"));
    sslHint_->setProperty("role", "secondary");
    sslHint_->setFont(uikit::font(FontRole::Status));
    sslHint_->setWordWrap(true);
    sslHint_->setContentsMargins(metric::focusInset, 0, 0, 0);
    sslHint_->hide();
    auto* sslBox = new QVBoxLayout;
    sslBox->setContentsMargins(0, 0, 0, 0);
    sslBox->setSpacing(metric::s4);
    sslBox->addWidget(ssl_);
    sslBox->addWidget(sslHint_);

    auto* group = new uikit::FormGroup(content);
    group->addRow(tr("Name"), name_);
    auto* server = new QHBoxLayout;
    server->setSpacing(metric::s4);
    server->addWidget(host_, 1);
    server->addWidget(port_);
    group->addRow(tr("Host"), withError(server, {host_, port_}));
    group->addRow(tr("Database"), database_);
    auto* userBox = new QHBoxLayout;
    userBox->addWidget(user_);
    group->addRow(tr("User"), withError(userBox, {user_}));
    group->addRow(tr("Password"), passwordBox);
    group->addRow(tr("SSL"), sslBox);

    const QString certificates = tr("Certificates (*.crt *.pem *.cer);;All Files (*)");
    // Empty trusts the certificates the system trusts.
    rootCert_ = addFileRow(group, tr("CA Certificate"), tr("System certificates"), certificates, &rootCertRow_);
    // The client's own certificate, for servers that log in by certificate.
    clientCert_ = addFileRow(group, tr("Client Certificate"), tr("None, sign in with the password"), certificates,
                             &clientCertRow_);
    clientKey_ = addFileRow(group, tr("Private Key"), tr("Key file"),
                            tr("Keys (*.key *.pem);;All Files (*)"), &clientKeyRow_);
    host_->setObjectName(QStringLiteral("host"));
    user_->setObjectName(QStringLiteral("user"));
    ssl_->setObjectName(QStringLiteral("sslMode"));
    rootCert_->setObjectName(QStringLiteral("caCertificate"));
    clientCert_->setObjectName(QStringLiteral("clientCertificate"));
    clientKey_->setObjectName(QStringLiteral("clientKey"));
    keyPassword_ = new QLineEdit(content);
    keyPassword_->setObjectName(QStringLiteral("keyPassword"));
    keyPassword_->setEchoMode(QLineEdit::Password);
    keyPassword_->setPlaceholderText(tr("Only if the key is encrypted"));
    keyPasswordRow_ = group->addRow(tr("Key Password"), keyPassword_);
    connect(ssl_, &QComboBox::currentTextChanged, this, &ConnectionSheet::updateSslRows);
    connect(clientCert_, &QLineEdit::textChanged, this, &ConnectionSheet::updateSslRows);
    // Until the user picks a mode, it follows the host: prefer is only safe locally.
    connect(ssl_, &QComboBox::activated, this, [this] {
        sslChosen_ = true;
        showSslHint();
    });
    connect(host_, &QLineEdit::textEdited, this, [this](const QString& host) {
        if (sslChosen_) return;
        ssl_->setCurrentIndex(qMax(0, ssl_->findData(rowan::defaultSslMode(host))));
        showSslHint();
    });
    updateSslRows();
    layout->addWidget(group);

    // Over SSH: the server is reached through another host first.
    ssh_ = new uikit::Switch(content);
    ssh_->setObjectName(QStringLiteral("overSsh"));
    ssh_->setAccessibleName(tr("Over SSH"));
    auto* sshSwitchRow = new QHBoxLayout;
    sshSwitchRow->addStretch();
    sshSwitchRow->addWidget(ssh_);
    sshHost_ = new QLineEdit(content);
    sshHost_->setObjectName(QStringLiteral("sshHost"));
    sshHost_->setPlaceholderText(tr("bastion.example.com"));
    sshPort_ = new QLineEdit(content);
    sshPort_->setObjectName(QStringLiteral("sshPort"));
    sshPort_->setAccessibleName(tr("SSH port"));
    sshPort_->setValidator(portValidator(sshPort_));
    sshPort_->setPlaceholderText(QString::number(kDefaultSshPort));
    sshPort_->setFixedWidth(kPortWidth);
    auto* sshServer = new QHBoxLayout;
    sshServer->setSpacing(metric::s4);
    sshServer->addWidget(sshHost_, 1);
    sshServer->addWidget(sshPort_);
    sshUser_ = new QLineEdit(content);
    sshUser_->setObjectName(QStringLiteral("sshUser"));
    sshAuth_ = new QComboBox(content);
    sshAuth_->setObjectName(QStringLiteral("sshAuth"));
    sshAuth_->addItem(tr("Password"));
    sshAuth_->addItem(tr("Key"));
    sshPassword_ = new QLineEdit(content);
    sshPassword_->setObjectName(QStringLiteral("sshPassword"));
    sshPassword_->setEchoMode(QLineEdit::Password);
    sshPassword_->setPlaceholderText(secretStoreName());
    sshPassphrase_ = new QLineEdit(content);
    sshPassphrase_->setObjectName(QStringLiteral("sshPassphrase"));
    sshPassphrase_->setEchoMode(QLineEdit::Password);
    sshPassphrase_->setPlaceholderText(tr("Only if the key is encrypted"));
    auto* sshGroup = new uikit::FormGroup(content);
    sshGroup->addRow(tr("Over SSH"), sshSwitchRow);
    sshHostRow_ = sshGroup->addRow(tr("SSH Host"), withError(sshServer, {sshHost_, sshPort_}));
    auto* sshUserBox = new QHBoxLayout;
    sshUserBox->addWidget(sshUser_);
    sshUserRow_ = sshGroup->addRow(tr("SSH User"), withError(sshUserBox, {sshUser_}));
    sshAuthRow_ = sshGroup->addRow(tr("Sign In With"), sshAuth_);
    // Kept as the database password can be: in the keychain, asked each time, or none.
    sshPasswordMode_ = new QComboBox(content);
    sshPasswordMode_->setObjectName(QStringLiteral("sshPasswordMode"));
    sshPasswordMode_->addItem(tr("Store in Keychain"), int(rowan::PasswordMode::Keychain));
    sshPasswordMode_->addItem(tr("Ask Every Time"), int(rowan::PasswordMode::Ask));
    sshPasswordMode_->addItem(tr("No Password"), int(rowan::PasswordMode::None));
    auto* sshPasswordRow = new QHBoxLayout;
    sshPasswordRow->setSpacing(metric::s8);
    sshPasswordRow->addWidget(sshPasswordMode_);
    sshPasswordRow->addWidget(sshPassword_, 1);
    sshPasswordRow_ = sshGroup->addRow(tr("SSH Password"), sshPasswordRow);
    connect(sshPasswordMode_, &QComboBox::currentIndexChanged, this, &ConnectionSheet::updateSshRows);
    sshKey_ = addFileRow(sshGroup, tr("Private Key"), tr("Agent or your usual keys"),
                         tr("Keys (*);;All Files (*)"), &sshKeyRow_);
    sshKey_->setObjectName(QStringLiteral("sshKey"));
    sshPassphraseRow_ = sshGroup->addRow(tr("Passphrase"), sshPassphrase_);
    connect(ssh_, &uikit::Switch::toggled, this, &ConnectionSheet::updateSshRows);
    connect(sshAuth_, &QComboBox::currentIndexChanged, this, &ConnectionSheet::updateSshRows);
    layout->addSpacing(metric::s12);
    layout->addWidget(sshGroup);

    // How the connection carries itself: a tag, a color to know it by, and how careful to be.
    tag_ = new QComboBox(content);
    tag_->setObjectName(QStringLiteral("connectionTag"));
    tag_->setAccessibleName(tr("Tag"));
    color_ = new uikit::ColorSwatches(content);
    color_->setObjectName(QStringLiteral("connectionColor"));
    color_->setAccessibleName(tr("Status Color"));
    const auto refreshColors = [this] {
        const QStringList names{tr("None"), tr("Red"), tr("Orange"), tr("Yellow"), tr("Green"), tr("Blue"), tr("Purple")};
        QList<uikit::ColorSwatches::Choice> choices{{QColor(), names[0]}};
        const QStringList tags = uikit::Theme::tagNames();
        for (int i = 0; i < tags.size(); ++i) choices.append({uikit::Theme::instance().tagColor(tags[i]), names[i + 1]});
        const int current = color_->currentIndex();
        color_->setChoices(choices);
        color_->setCurrentIndex(qMax(0, current));
    };
    refreshColors();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, color_, refreshColors);
    auto* colorRow = new QHBoxLayout;
    colorRow->addWidget(color_);
    colorRow->addStretch();
    safeMode_ = new QComboBox(content);
    safeMode_->setObjectName(QStringLiteral("safeMode"));
    safeMode_->setAccessibleName(tr("Safe Mode"));
    for (rowan::SafeMode level : {rowan::SafeMode::Silent, rowan::SafeMode::Alert1, rowan::SafeMode::Alert2,
                                  rowan::SafeMode::Safe1, rowan::SafeMode::Safe2})
        safeMode_->addItem(connectiontags::safeModeTitle(level), int(level));
    safeModeHint_ = new QLabel(content);
    safeModeHint_->setObjectName(QStringLiteral("safeModeHint"));
    safeModeHint_->setProperty("role", "secondary");
    safeModeHint_->setFont(uikit::font(FontRole::Status));
    safeModeHint_->setWordWrap(true);
    safeModeHint_->setContentsMargins(metric::focusInset, 0, 0, 0);
    auto* safeModeBox = new QVBoxLayout;
    safeModeBox->setContentsMargins(0, 0, 0, 0);
    safeModeBox->setSpacing(metric::s4);
    safeModeBox->addWidget(safeMode_);
    safeModeBox->addWidget(safeModeHint_);
    unlock_ = new QLineEdit(content);
    unlock_->setObjectName(QStringLiteral("safeModePassword"));
    unlock_->setAccessibleName(tr("Database password"));
    unlock_->setPlaceholderText(tr("The database password, to lower Safe Mode"));
    unlock_->setEchoMode(QLineEdit::Password);
    readOnly_ = new uikit::Switch(content);
    readOnly_->setObjectName(QStringLiteral("readOnly"));
    readOnly_->setAccessibleName(tr("Read-only"));
    // The hint under the control, as the other rows have theirs.
    auto* readOnlySwitch = new QHBoxLayout;
    readOnlySwitch->setContentsMargins(0, 0, 0, 0);
    readOnlySwitch->addWidget(readOnly_);
    readOnlySwitch->addStretch();
    auto* readOnlyHint = new QLabel(tr("Edits are off, and the server refuses writes."), content);
    readOnlyHint->setObjectName(QStringLiteral("readOnlyHint"));
    readOnlyHint->setProperty("role", "secondary");
    readOnlyHint->setFont(uikit::font(FontRole::Status));
    readOnlyHint->setWordWrap(true);
    readOnlyHint->setContentsMargins(metric::focusInset, 0, 0, 0);
    auto* readOnlyRow = new QVBoxLayout;
    readOnlyRow->setContentsMargins(0, 0, 0, 0);
    readOnlyRow->setSpacing(metric::s4);
    readOnlyRow->addLayout(readOnlySwitch);
    readOnlyRow->addWidget(readOnlyHint);
    auto* manner = new uikit::FormGroup(content);
    manner->addRow(tr("Tag"), tag_);
    manner->addRow(tr("Status Color"), colorRow);
    manner->addRow(tr("Safe Mode"), safeModeBox);
    auto* unlockBox = new QHBoxLayout;
    unlockBox->addWidget(unlock_);
    unlockRow_ = manner->addRow(tr("Password"), withError(unlockBox, {unlock_}));
    unlockRow_->hide();
    manner->addRow(tr("Read-only"), readOnlyRow);

    // SQL run after every connect, like SET search_path or SET ROLE.
    bootstrap_ = new QPlainTextEdit(content);
    bootstrap_->setObjectName(QStringLiteral("bootstrap"));
    bootstrap_->setAccessibleName(tr("Bootstrap commands"));
    bootstrap_->setPlaceholderText(tr("SET search_path TO app, public;"));
    bootstrap_->setFont(uikit::font(FontRole::Code));
    bootstrap_->setTabChangesFocus(true);
    bootstrap_->setProperty("pane", true);  // filled and rounded like the fields above it
    bootstrap_->setFixedHeight(QFontMetrics(bootstrap_->font()).lineSpacing() * kBootstrapLines + 2 * metric::s8);
    (new SqlHighlight(bootstrap_->document()))->setEnabled(true);
    auto* advanced = new uikit::FormGroup(content);
    // Room above and below, so the editor's frame doesn't meet the group's.
    auto* bootstrapBox = new QHBoxLayout;
    bootstrapBox->setContentsMargins(0, metric::s4, 0, metric::s4);
    bootstrapBox->addWidget(bootstrap_);
    advanced->addRow(tr("Bootstrap Commands"), bootstrapBox);

    // Every group's controls start on one line, as in System Settings.
    const int labels = qMax(qMax(group->labelWidth(), manner->labelWidth()), qMax(sshGroup->labelWidth(), advanced->labelWidth()));
    for (uikit::FormGroup* each : {group, sshGroup, manner, advanced}) each->setMinimumLabelWidth(labels);
    connect(tag_, &QComboBox::activated, this, &ConnectionSheet::tagChosen);
    connect(safeMode_, &QComboBox::currentIndexChanged, this, &ConnectionSheet::showSafeModeHint);
    fillTags({});
    showSafeModeHint();
    layout->addSpacing(metric::s12);
    layout->addWidget(manner);
    layout->addSpacing(metric::s12);
    layout->addWidget(advanced);
    updatePasswordRows();
    updateSshRows();

    result_ = new QLabel(content);
    result_->setObjectName(QStringLiteral("connectionResult"));
    result_->setWordWrap(true);
    result_->setFont(uikit::font(FontRole::Status));
    result_->setTextFormat(Qt::RichText);
    result_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    result_->hide();
    // A quiet second line under a result, like a certificate nobody checked.
    resultNote_ = new QLabel(content);
    resultNote_->setObjectName(QStringLiteral("connectionResultNote"));
    resultNote_->setProperty("role", "secondary");
    resultNote_->setFont(uikit::font(FontRole::Status));
    resultNote_->setWordWrap(true);
    resultNote_->setTextFormat(Qt::PlainText);
    resultNote_->hide();
    details_ = new QLabel(content);
    details_->setObjectName(QStringLiteral("connectionDetails"));
    details_->setProperty("role", "secondary");
    details_->setFont(uikit::font(FontRole::Status));
    details_->setWordWrap(true);
    details_->setTextFormat(Qt::PlainText);
    details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details_->hide();
    // Show Details: libpq's own words under the plain line, and back.
    connect(result_, &QLabel::linkActivated, this, [this] {
        detailsShown_ = !detailsShown_;
        renderResult();
    });
    layout->addWidget(details_);
    layout->addStretch();
    body_ = new uikit::SheetBody(form, content);
    outer->addWidget(body_, 1);

    testButton_ = new QPushButton(tr("Test"), content);
    testButton_->setObjectName(QStringLiteral("testButton"));
    auto* cancel = new QPushButton(tr("Cancel"), content);
    // Both, always: Save keeps it without connecting. New: Connect is the default. Edit: Save.
    connect_ = new QPushButton(tr("Connect"), content);
    connect_->setObjectName(QStringLiteral("connectButton"));
    save_ = new QPushButton(tr("Save"), content);
    save_->setObjectName(QStringLiteral("saveButton"));
    buttons_ = new QHBoxLayout;
    buttons_->setContentsMargins(metric::sheetMarginX - metric::focusInset, 0, metric::sheetMarginX - metric::focusInset, 0);
    buttons_->setSpacing(metric::buttonSpacing);
    buttons_->addWidget(testButton_);
    // What Test found, pinned above the buttons so it shows wherever the form is
    // scrolled, across the sheet's width so a long answer stays a line or two.
    auto* resultBox = new QVBoxLayout;
    resultBox->setContentsMargins(metric::sheetMarginX, 0, metric::sheetMarginX, 0);
    resultBox->setSpacing(0);
    resultBox->addWidget(result_);
    resultBox->addWidget(resultNote_);
    outer->addLayout(resultBox);
    buttons_->addStretch();
    buttons_->addWidget(cancel);
    buttons_->addWidget(save_);
    buttons_->addWidget(connect_);
    outer->addLayout(buttons_);
    setContent(content);

    // Test again while it runs: Stop.
    connect(testButton_, &QPushButton::clicked, this, [this] {
        if (probe_) cancelTest(tr("Test stopped."));
        else test();
    });
    connect(cancel, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    // Closed: a Test or password check still going has nothing left to answer.
    connect(this, &SlidePanel::openChanged, this, [this](bool open) {
        if (open) return;
        cancelTest({});
        dropUnlockCheck();
    });
    connect(this, &SlidePanel::opened, name_, qOverload<>(&QWidget::setFocus));
    connect(connect_, &QPushButton::clicked, this, [this] {
        if (!validate()) return;
        cancelTest({});
        unlockThen([this] {
            slideClosed();
            emit accepted(params());
        });
    });
    connect(save_, &QPushButton::clicked, this, [this] {
        if (!validate()) return;
        cancelTest({});
        unlockThen([this] {
            slideClosed();
            emit saved(params());
        });
    });
    // Enter in any field does what the highlighted button does, as in a dialog.
    for (QLineEdit* field : content->findChildren<QLineEdit*>())
        connect(field, &QLineEdit::returnPressed, this, [this] {
            if (QPushButton* main = save_->isDefault() ? save_ : connect_; main->isEnabled()) main->click();
        });
    // Typing in a field that was wrong takes its message away.
    for (QLineEdit* field : fieldErrors_.keys())
        connect(field, &QLineEdit::textEdited, this, [this, field] {
            if (errorField_ == field) clearFieldError();
        });
}

// A message under the given fields, hidden until one of them is wrong.
QLabel* ConnectionSheet::errorLabel(const QList<QLineEdit*>& fields) {
    auto* label = new QLabel(this);
    label->setObjectName(QStringLiteral("fieldError"));
    label->setProperty("role", "danger");
    label->setFont(uikit::font(FontRole::Status));
    label->setWordWrap(true);
    label->setContentsMargins(metric::focusInset, 0, 0, 0);  // under the field's edge, not its ring
    label->hide();
    for (QLineEdit* field : fields) fieldErrors_.insert(field, label);
    return label;
}

QLayout* ConnectionSheet::withError(QLayout* controls, const QList<QLineEdit*>& fields) {
    auto* box = new QVBoxLayout;
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(metric::s4);
    box->addLayout(controls);
    box->addWidget(errorLabel(fields));
    return box;
}

QString ConnectionSheet::fieldError() const {
    QLabel* label = errorField_ ? fieldErrors_.value(errorField_) : nullptr;
    return label && !label->isHidden() ? label->text() : QString();
}

void ConnectionSheet::clearFieldError() {
    if (QLabel* label = errorField_ ? fieldErrors_.value(errorField_) : nullptr) label->hide();
    delete ring_;
    errorField_ = nullptr;
    if (body_) body_->updateGeometry();
}

// Said under the field, ringed in red, with the focus in it and both in view.
void ConnectionSheet::showFieldError(QLineEdit* field, const QString& text) {
    clearFieldError();
    QLabel* label = fieldErrors_.value(field);
    errorField_ = field;
    label->setText(text);
    label->show();
    ring_ = new ErrorRing(field);
    field->setFocus();
    field->selectAll();
    body_->updateGeometry();
    // Once the message has its room, the field and the message under it are in view.
    QTimer::singleShot(0, this, [this, field = QPointer<QLineEdit>(field), label = QPointer<QLabel>(label)] {
        if (!field || !label || errorField_ != field) return;
        body_->ensureWidgetVisible(label, 0, metric::s8);
        body_->ensureWidgetVisible(field, 0, metric::s8);
    });
}

// Each field that's wrong says so under it, and takes the focus.
bool ConnectionSheet::validate() {
    clearFieldError();
    const auto fail = [this](QLineEdit* field, const QString& text) {
        showFieldError(field, text);
        return false;
    };
    if (host_->text().trimmed().isEmpty()) return fail(host_, tr("Enter the server's host name or address."));
    if (!portOk(port_->text())) return fail(port_, tr("The port is a number from 1 to %1.").arg(kMaxPort));
    if (user_->text().trimmed().isEmpty()) return fail(user_, tr("Enter the user to sign in as."));
    if (passwordMode() == rowan::PasswordMode::Command && passwordCommand_->text().trimmed().isEmpty())
        return fail(passwordCommand_, tr("Enter the command that prints the password."));
    if (ssh_->isChecked()) {
        if (sshHost_->text().trimmed().isEmpty()) return fail(sshHost_, tr("Enter the SSH server's host name."));
        if (!portOk(sshPort_->text())) return fail(sshPort_, tr("The SSH port is a number from 1 to %1.").arg(kMaxPort));
        if (sshUser_->text().trimmed().isEmpty()) return fail(sshUser_, tr("Enter the SSH user."));
    }
    return true;
}

// The Test in flight is let go: its answer, whenever it comes, goes nowhere.
void ConnectionSheet::cancelTest(const QString& message) {
    if (probe_) {
        probe_->disconnect(this);
        probe_->deleteLater();
        probe_ = nullptr;
    }
    ++testRun_;
    testButton_->setText(tr("Test"));
    if (!message.isEmpty()) showResult(message, Token::TextSecondary);
}

// The same for a password check: an answer after Cancel mustn't save or connect.
void ConnectionSheet::dropUnlockCheck() {
    if (!unlockProbe_) return;
    unlockProbe_->disconnect(this);
    unlockProbe_->deleteLater();
    unlockProbe_ = nullptr;
}

void ConnectionSheet::showSslHint() {
    const QString mode = ssl_->currentData().toString();
    // Picked for the user, so say why; once picked by hand it's theirs.
    const bool chosenForThem = !sslChosen_ && mode == QLatin1String("require");
    sslHint_->setText(chosenForThem ? tr("Required for a server on another computer, so nothing crosses the network unencrypted.")
                                    : QString());
    sslHint_->setVisible(chosenForThem);
    body_->updateGeometry();
}

// None, the tags, the one this connection wears if it's not listed, then New Tag.
void ConnectionSheet::fillTags(const QString& select) {
    tag_->clear();
    tag_->addItem(tr("No Tag"), QString());
    bool found = select.isEmpty();
    for (const connectiontags::Tag& tag : connectiontags::all()) {
        tag_->addItem(tag.name, tag.name);
        if (tag.name.compare(select, Qt::CaseInsensitive) == 0) found = true;
    }
    if (!found) tag_->addItem(select, select);
    tag_->insertSeparator(tag_->count());
    tag_->addItem(tr("Add/Remove Tags…"), kManageTags);
    const int at = select.isEmpty() ? 0 : tag_->findData(select, Qt::UserRole, Qt::MatchFixedString);
    tag_->setCurrentIndex(qMax(0, at));
    lastTag_ = tag_->currentIndex();
}

// A tag brings its color and protection; either can still be changed after.
void ConnectionSheet::tagChosen() {
    const QString name = tag_->currentData().toString();
    // Add/Remove Tags…: the tags sheet; the tag picked before stays picked meanwhile.
    if (name == kManageTags) {
        tag_->setCurrentIndex(lastTag_);
        if (!tags_) {
            tags_ = new TagsSheet(host());
            connect(tags_, &TagsSheet::changed, this, [this] {
                const QSignalBlocker block(tag_);
                fillTags(tag_->itemData(lastTag_).toString());
            });
        }
        tags_->present();
        return;
    }
    lastTag_ = tag_->currentIndex();
    const connectiontags::Tag tag = connectiontags::find(name);
    if (tag.name.isEmpty()) return;  // None, or a tag that's gone: leave the rest alone
    color_->setCurrentIndex(int(uikit::Theme::tagNames().indexOf(tag.color)) + 1);
    setSafeMode(tag.safeMode);
    readOnly_->setChecked(tag.readOnly);
}


rowan::SafeMode ConnectionSheet::safeMode() const { return rowan::SafeMode(safeMode_->currentData().toInt()); }

void ConnectionSheet::setSafeMode(rowan::SafeMode mode) {
    safeMode_->setCurrentIndex(qMax(0, safeMode_->findData(int(mode))));
    showSafeModeHint();
}

void ConnectionSheet::showSafeModeHint() {
    safeModeHint_->setText(connectiontags::safeModeHint(safeMode()));
    unlockRow_->setVisible(lowersSafeMode());
    if (!lowersSafeMode()) unlock_->clear();
    if (body_) body_->updateGeometry();
}

bool ConnectionSheet::lowersSafeMode() const {
    return !editing_.id.isEmpty() && rowan::safeModeWantsPassword(editing_.safeMode) &&
           !rowan::safeModeWantsPassword(safeMode());
}

// The stored password is checked here; without one (asked for, a command), a connection
// made with what was typed is the proof.
void ConnectionSheet::unlockThen(std::function<void()> proceed) {
    if (!lowersSafeMode()) {
        proceed();
        return;
    }
    const QString typed = unlock_->text();
    const QString wrong = tr("That isn't the database password for %1.").arg(editing_.name);
    if (!presentedPassword_.isEmpty()) {
        if (typed == presentedPassword_) proceed();
        else showFieldError(unlock_, wrong);
        return;
    }
    dropUnlockCheck();
    auto* probe = new Session(factory_, this);
    unlockProbe_ = probe;
    showResult(tr("Checking the password…"), Token::TextSecondary);
    connect(probe, &Session::opened, this, [this, probe, proceed] {
        probe->deleteLater();
        unlockProbe_ = nullptr;
        result_->hide();
        resultNote_->hide();
        details_->hide();
        proceed();
    });
    connect(probe, &Session::openFailed, this, [this, probe, wrong](const QString& error) {
        probe->deleteLater();
        unlockProbe_ = nullptr;
        // Only the server turning the password down says it's wrong; a server that
        // can't be reached says that instead.
        const bool refused = error.contains(QLatin1String("password authentication failed")) ||
                             error.contains(QLatin1String("no password supplied"));
        if (refused) {
            result_->hide();
            resultNote_->hide();
            showFieldError(unlock_, wrong);
            return;
        }
        const ConnectError explained = explainConnectError(error, editing_.host, editing_.port);
        showResult(tr("Couldn't check the password: %1").arg(explained.summary), Token::DangerText, explained.details);
        unlock_->selectAll();
        unlock_->setFocus();
    });
    probe->open(unlockCheck(typed));
}

// The saved server, as it was before this edit, with the password typed: a host
// changed in the form can't vouch for itself.
ConnectParams ConnectionSheet::unlockCheck(const QString& typed) const {
    ConnectParams check;
    check.profile = editing_;
    check.profile.passwordMode = rowan::PasswordMode::Ask;  // exactly what was typed, no command or keychain
    check.profile.bootstrap.clear();
    check.password = typed;
    check.sslKeyPassword = presentedKeyPassword_;
    check.sshSecret = presentedSshSecret_;
    return check;
}

QLineEdit* ConnectionSheet::addFileRow(uikit::FormGroup* group, const QString& label, const QString& placeholder,
                                       const QString& filter, QWidget** row) {
    auto* path = new PathField(group);
    path->setPlaceholderText(placeholder);
    path->setClearButtonEnabled(true);
    auto* choose = new QPushButton(tr("Choose…"), group);
    auto* controls = new QHBoxLayout;
    controls->setSpacing(metric::s4);
    controls->addWidget(path, 1);
    controls->addWidget(choose);
    *row = group->addRow(label, controls);
    connect(choose, &QPushButton::clicked, this, [this, path, label, filter] {
        const QString file = QFileDialog::getOpenFileName(window(), tr("Choose %1").arg(label),
                                                          QFileInfo(path->text()).path(), filter);
        // Kept in Rowan's own folder, so cleaning out Downloads doesn't break the profile.
        if (!file.isEmpty()) path->setText(QDir::toNativeSeparators(rowan::adoptCertificate(file)));
    });
    return path;
}

// The CA matters only where the server's certificate is checked; libpq sends a
// client certificate in any mode that can use TLS.
bool ConnectionSheet::sslVerifies(const QString& mode) { return mode.startsWith(QLatin1String("verify-")); }
bool ConnectionSheet::sslSendsClientCert(const QString& mode) { return !mode.isEmpty() && mode != QLatin1String("disable"); }

void ConnectionSheet::updateSslRows() {
    const QString mode = ssl_->currentData().toString();
    const bool clientCert = sslSendsClientCert(mode) && !clientCert_->text().trimmed().isEmpty();
    rootCertRow_->setVisible(sslVerifies(mode));
    clientCertRow_->setVisible(sslSendsClientCert(mode));
    clientKeyRow_->setVisible(clientCert);
    keyPasswordRow_->setVisible(clientCert);
    // The scroll area doesn't hear its content change size; tell the sheet's layout.
    if (body_) body_->updateGeometry();
}

rowan::PasswordMode ConnectionSheet::passwordMode() const {
    return rowan::PasswordMode(passwordMode_->currentData().toInt());
}

// The field the mode needs, and a line on what happens to it.
void ConnectionSheet::updatePasswordRows() {
    const rowan::PasswordMode mode = passwordMode();
    password_->setVisible(mode == rowan::PasswordMode::Keychain || mode == rowan::PasswordMode::Ask);
    passwordCommand_->setVisible(mode == rowan::PasswordMode::Command);
    switch (mode) {
    case rowan::PasswordMode::Keychain: passwordHint_->setText(secretStoreName()); break;
    case rowan::PasswordMode::Ask: passwordHint_->setText(tr("Not saved. Rowan asks for it each time.")); break;
    case rowan::PasswordMode::None: passwordHint_->setText(tr("The server asks for no password.")); break;
    case rowan::PasswordMode::Command:
        passwordHint_->setText(tr("Runs as you connect; the first line it prints is the password."));
        break;
    }
    password_->setPlaceholderText(mode == rowan::PasswordMode::Ask ? tr("Only for Test Connection") : QString());
    if (body_) body_->updateGeometry();
}

void ConnectionSheet::updateSshRows() {
    const bool on = ssh_->isChecked();
    const bool key = sshAuth_->currentIndex() == 1;
    for (QWidget* row : {sshHostRow_, sshUserRow_, sshAuthRow_}) row->setVisible(on);
    sshPasswordRow_->setVisible(on && !key);
    const auto sshMode = rowan::PasswordMode(sshPasswordMode_->currentData().toInt());
    sshPassword_->setVisible(sshMode != rowan::PasswordMode::None);
    sshPassword_->setPlaceholderText(sshMode == rowan::PasswordMode::Ask ? tr("Only for Test Connection") : secretStoreName());
    sshKeyRow_->setVisible(on && key);
    sshPassphraseRow_->setVisible(on && key);
    if (body_) body_->updateGeometry();
}

void ConnectionSheet::present(const rowan::ConnectionProfile& profile, const QString& password,
                              const QString& keyPassword, const QString& sshSecret) {
    // A Test from the last time the form was used has nothing to say here.
    cancelTest({});
    dropUnlockCheck();
    detailsShown_ = false;
    editing_ = profile;
    presentedKeyPassword_ = keyPassword;
    presentedSshSecret_ = sshSecret;
    sslChosen_ = !profile.id.isEmpty();
    const bool editing = !profile.id.isEmpty();
    title_->setText(editing ? tr("Edit Connection") : tr("New Connection"));
    for (QPushButton* button : {connect_, save_}) {
        button->setProperty("primary", false);
        button->setDefault(false);
    }
    QPushButton* main = editing ? save_ : connect_;
    main->setProperty("primary", true);
    main->setDefault(true);
    for (QPushButton* button : {connect_, save_}) button->style()->polish(button);
    // The default button sits last, at the right edge.
    QPushButton* other = editing ? connect_ : save_;
    buttons_->removeWidget(main);
    buttons_->insertWidget(buttons_->indexOf(other) + 1, main);
    clearFieldError();
    name_->setText(profile.name);
    host_->setText(profile.host);
    // A new connection leaves the default to the placeholder.
    port_->setText(editing || profile.port != kDefaultPort ? QString::number(profile.port) : QString());
    database_->setText(profile.database);
    user_->setText(profile.user);
    password_->setText(password);
    ssl_->setCurrentIndex(qMax(0, ssl_->findData(profile.sslMode)));
    rootCert_->setText(QDir::toNativeSeparators(profile.sslRootCert));
    clientCert_->setText(QDir::toNativeSeparators(profile.sslCert));
    clientKey_->setText(QDir::toNativeSeparators(profile.sslKey));
    keyPassword_->setText(keyPassword);
    const int tag = int(uikit::Theme::tagNames().indexOf(profile.color));
    color_->setCurrentIndex(tag + 1);  // 0 is none
    fillTags(profile.label);
    presentedPassword_ = profile.passwordMode == rowan::PasswordMode::Keychain ? password : QString();
    // A new one starts at Settings' default, unless it came with a level (a URL's).
    setSafeMode(editing || profile.safeMode != rowan::SafeMode::Silent ? profile.safeMode
                                                                       : SafetyOptions::instance().defaultSafeMode());
    readOnly_->setChecked(profile.readOnly());
    password_->setEchoMode(QLineEdit::Password);
    passwordMode_->setCurrentIndex(qMax(0, passwordMode_->findData(int(profile.passwordMode))));
    passwordCommand_->setText(profile.passwordCommand);
    ssh_->setChecked(profile.ssh.enabled);
    sshHost_->setText(profile.ssh.host);
    sshPort_->setText(profile.ssh.port == kDefaultSshPort ? QString() : QString::number(profile.ssh.port));
    sshUser_->setText(profile.ssh.user);
    sshAuth_->setCurrentIndex(profile.ssh.useKey ? 1 : 0);
    sshPasswordMode_->setCurrentIndex(qMax(0, sshPasswordMode_->findData(int(profile.ssh.passwordMode))));
    sshKey_->setText(QDir::toNativeSeparators(profile.ssh.keyPath));
    sshPassword_->setText(profile.ssh.useKey ? QString() : sshSecret);
    sshPassphrase_->setText(profile.ssh.useKey ? sshSecret : QString());
    bootstrap_->setPlainText(profile.bootstrap);
    updatePasswordRows();
    updateSshRows();
    updateSslRows();
    showSslHint();
    result_->hide();
    resultNote_->hide();
    details_->hide();
    // Always from the top, the name first, wherever the last form was left.
    if (body_) body_->verticalScrollBar()->setValue(0);
    slideOpen();
}

ConnectParams ConnectionSheet::params() const {
    ConnectParams out;
    out.profile = editing_;
    out.profile.host = host_->text().trimmed();
    out.profile.port = port_->text().isEmpty() ? kDefaultPort : port_->text().toInt();
    out.profile.database = database_->text().trimmed();
    out.profile.user = user_->text().trimmed();
    out.profile.sslMode = ssl_->currentData().toString();
    // Typed paths are copied in too, the same as chosen ones. A path the mode hides
    // isn't kept: under Required a stored CA would quietly make it Verify CA.
    out.profile.sslRootCert = sslVerifies(out.profile.sslMode) ? rowan::adoptCertificate(rootCert_->text()) : QString();
    const bool client = sslSendsClientCert(out.profile.sslMode);
    out.profile.sslCert = client ? rowan::adoptCertificate(clientCert_->text()) : QString();
    out.profile.sslKey = client && !out.profile.sslCert.isEmpty() ? rowan::adoptCertificate(clientKey_->text()) : QString();
    out.profile.name = name_->text().trimmed();
    if (out.profile.name.isEmpty()) out.profile.name = out.profile.host;
    out.profile.color = uikit::Theme::tagNames().value(color_->currentIndex() - 1);
    const QString tag = tag_->currentData().toString();
    out.profile.label = tag == kManageTags ? QString() : tag;
    out.profile.safeMode = safeMode();
    out.profile.readOnlyConnection = readOnly_->isChecked();
    out.profile.passwordMode = passwordMode();
    out.profile.passwordCommand = passwordCommand_->text().trimmed();
    out.password = out.profile.passwordMode == rowan::PasswordMode::None ? QString() : password_->text();
    out.sslKeyPassword = out.profile.sslCert.isEmpty() ? QString() : keyPassword_->text();
    out.profile.ssh.enabled = ssh_->isChecked();
    out.profile.ssh.host = sshHost_->text().trimmed();
    out.profile.ssh.port = sshPort_->text().isEmpty() ? kDefaultSshPort : sshPort_->text().toInt();
    out.profile.ssh.user = sshUser_->text().trimmed();
    out.profile.ssh.useKey = sshAuth_->currentIndex() == 1;
    out.profile.ssh.keyPath = out.profile.ssh.useKey ? QDir::fromNativeSeparators(sshKey_->text().trimmed()) : QString();
    out.profile.ssh.passwordMode = out.profile.ssh.useKey ? rowan::PasswordMode::Keychain : rowan::PasswordMode(sshPasswordMode_->currentData().toInt());
    out.sshSecret = !out.profile.ssh.enabled  ? QString()
                    : out.profile.ssh.useKey ? sshPassphrase_->text()
                    : out.profile.ssh.passwordMode == rowan::PasswordMode::None ? QString()
                                             : sshPassword_->text();
    out.profile.bootstrap = bootstrap_->toPlainText().trimmed();
    return out;
}

void ConnectionSheet::showResult(const QString& text, Token token, const QString& details, const QString& note) {
    resultText_ = text;
    resultNote_->setText(note);
    resultDetails_ = details;
    detailsShown_ = false;
    // A style sheet role, not a palette, so the color follows a theme switch.
    const char* role = token == Token::DangerText ? "danger"
                     : token == Token::Warning    ? "warning"
                     : token == Token::Success    ? "success"
                                                  : "secondary";
    if (result_->property("role").toString() != QLatin1String(role)) {
        result_->setProperty("role", role);
        result_->style()->unpolish(result_);
        result_->style()->polish(result_);
    }
    renderResult();
}

QString ConnectionSheet::resultText() const {
    return detailsShown_ && !resultDetails_.isEmpty() ? resultText_ + QLatin1Char('\n') + resultDetails_ : resultText_;
}

// The plain line, then Show Details for libpq's own words when there are any.
void ConnectionSheet::renderResult() {
    const auto html = [](const QString& text) { return text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")); };
    QString text = html(resultText_);
    // The link takes the palette's link color, the accent, so it follows the theme too.
    if (!resultDetails_.isEmpty())
        text += QStringLiteral(" <a href=\"details\" style=\"text-decoration:none\">%1</a>")
                    .arg(detailsShown_ ? tr("Hide Details") : tr("Show Details"));
    result_->setText(text);
    result_->show();
    resultNote_->setVisible(!resultNote_->text().isEmpty());
    details_->setText(resultDetails_);
    const bool details = detailsShown_ && !resultDetails_.isEmpty();
    details_->setVisible(details);
    if (body_) body_->updateGeometry();
    // Details sit at the end of the form; Show Details scrolls down to them.
    if (details)
        QTimer::singleShot(0, details_, [this] { body_->ensureWidgetVisible(details_, 0, metric::s8); });
}

void ConnectionSheet::test() {
    if (!validate()) return;
    cancelTest({});
    auto* probe = new Session(factory_, this);
    probe_ = probe;
    const int run = testRun_;
    // The button stays where the focus is and becomes Stop while it runs.
    testButton_->setText(tr("Stop"));
    showResult(tr("Connecting…"), Token::TextSecondary);

    const auto finish = [this, probe, run](const QString& text, Token token, const QString& details = {}, const QString& note = {}) {
        if (run != testRun_) return;  // stopped, or the form moved on
        probe_ = nullptr;
        probe->deleteLater();
        testButton_->setText(tr("Test"));
        showResult(text, token, details, note);
    };
    const QString host = host_->text().trimmed();
    const ConnectParams sent = params();
    const int port = sent.profile.port;
    const bool ssh = ssh_->isChecked();
    const QString sshHost = sshHost_->text().trimmed();
    // Through SSH, each hop gets its own line: which one failed is the first thing to know.
    connect(probe, &Session::opened, this, [finish, host, ssh, sshHost](const rowan::ServerInfo& info) {
        const SecurityCue cue = securityCue(info, host);
        QString text;
        if (ssh) text = QStringLiteral("✓ ") + tr("SSH: through %1").arg(sshHost) + QLatin1Char('\n');
        text += QStringLiteral("✓ ") + tr("Connected to %1").arg(info.version);
        // It worked: green either way. A certificate nobody checked is a quiet note
        // under it, not a warning over a good result.
        if (info.encrypted && cue.warning) {
            finish(text, Token::Success, {}, cue.text + QStringLiteral(". ") + cue.reason);
            return;
        }
        finish(text + QStringLiteral(" · ") + cue.text, cue.warning ? Token::Warning : Token::Success);
    });
    connect(probe, &Session::openFailed, this, [this, finish, host, port, ssh, sshHost](const QString& error) {
        if (ssh && hostkey::asks(error)) {
            if (!confirm_) confirm_ = new ConfirmSheet(this->host());
            hostkey::askToTrust(confirm_, error, [this] { test(); });
        }
        // SSH errors come with their own plain line; libpq's are put into one here.
        const ConnectError explained = explainConnectError(hostkey::brief(error), host, port);
        QString text = QStringLiteral("✗ ") + explained.summary;
        if (ssh && !explained.summary.startsWith(QStringLiteral("SSH")))
            text = QStringLiteral("✓ ") + tr("SSH: through %1").arg(sshHost) + QLatin1Char('\n') + text;
        const QString details = hostkey::hasDetails(error) ? explainConnectError(error, host, port).details : explained.details;
        finish(text, Token::DangerText, details);
    });
    // A command's password is fetched first, as connecting would.
    passwordsource::resolve(sent, this, [this, probe, run, finish](const ConnectParams& resolved, const QString& error) {
        if (!error.isEmpty()) {
            finish(QStringLiteral("✗ ") + error, Token::DangerText);
            return;
        }
        if (run == testRun_ && probe == probe_) probe->open(resolved);
    });
}
