#include "PasscodeLock.h"

#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include "AppIcon.h"
#include "Pbkdf2.h"
#include "SecretStore.h"
#include "uikit/FramelessWindow.h"
#include "uikit/NativeWindow.h"
#include "uikit/SlidePanel.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"
#include "uikit/WindowDots.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

// A locked window still minimizes and closes from its own dots; Close asks as it always does.
QWidget* dotsOf(const QWidget* window) {
    const auto* frameless = qobject_cast<const uikit::FramelessWindow*>(window);
    return frameless ? frameless->titleBar()->dots() : nullptr;
}

const QString kEnabledKey = QStringLiteral("security/passcode");
const QString kAutoLockKey = QStringLiteral("security/autoLock");
const QString kScheme = QStringLiteral("pbkdf2-sha256");
constexpr int kIterations = 120000;  // slow enough to guess at, quick enough to unlock with
constexpr int kSaltBytes = 16;
constexpr int kHashBytes = 32;
constexpr int kDefaultAutoLock = 300;
constexpr int kCardWidth = 320;
constexpr int kAppIcon = 64;  // as About shows it
constexpr qint64 kMsPerSecond = 1000;

QString keychainName() {
#ifdef Q_OS_MACOS
    return PasscodeLock::tr("your Keychain");
#else
    return PasscodeLock::tr("Windows Credential Manager");
#endif
}

bool sameBytes(const QByteArray& a, const QByteArray& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;  // every byte compared, so how long it took says nothing
    for (qsizetype i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

}  // namespace

PasscodeLock& PasscodeLock::instance() {
    static PasscodeLock* lock = new PasscodeLock;  // lives as long as the app
    return *lock;
}

PasscodeLock::PasscodeLock() : awayTimer_(new QTimer(this)) {
    QSettings settings;
    enabled_ = settings.value(kEnabledKey, false).toBool();
    const int seconds = settings.value(kAutoLockKey, kDefaultAutoLock).toInt();
    autoLock_ = autoLockChoices().contains(seconds) ? seconds : kDefaultAutoLock;
    awayTimer_->setSingleShot(true);
    connect(awayTimer_, &QTimer::timeout, this, [this] {
        if (enabled_) lock();
    });
    if (qApp) {
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive) foregrounded(QDateTime::currentDateTimeUtc());
            else if (!away_.isValid()) backgrounded(QDateTime::currentDateTimeUtc());
        });
        qApp->installEventFilter(this);
    }
}

// Apart for each app name, so a test run never touches the real one.
QString PasscodeLock::key() const { return QCoreApplication::organizationName() + QStringLiteral("/passcode"); }

void PasscodeLock::setAutoLockSeconds(int seconds) {
    if (!autoLockChoices().contains(seconds) || seconds == autoLock_) return;
    autoLock_ = seconds;
    QSettings().setValue(kAutoLockKey, seconds);
    emit changed();
}

QString PasscodeLock::hash(const QString& passcode, const QByteArray& salt, int iterations) {
    const QByteArray key = rowan::pbkdf2Sha256(passcode.toUtf8(), salt, iterations, kHashBytes);
    return QStringLiteral("%1$%2$%3$%4")
        .arg(kScheme)
        .arg(iterations)
        .arg(QString::fromLatin1(salt.toBase64()), QString::fromLatin1(key.toBase64()));
}

QString PasscodeLock::hashNew(const QString& passcode) {
    QByteArray salt(kSaltBytes, Qt::Uninitialized);
    QRandomGenerator::system()->generate(salt.begin(), salt.end());
    return hash(passcode, salt, kIterations);
}

bool PasscodeLock::matches(const QString& passcode, const QString& stored) {
    const QStringList parts = stored.split(QLatin1Char('$'));
    if (parts.size() != 4 || parts[0] != kScheme) return false;
    bool ok = false;
    const int iterations = parts[1].toInt(&ok);
    if (!ok || iterations <= 0) return false;
    const QByteArray salt = QByteArray::fromBase64(parts[2].toLatin1());
    const QString again = hash(passcode, salt, iterations);
    return sameBytes(again.toLatin1(), stored.toLatin1());
}

void PasscodeLock::stored(std::function<void(const QString&)> done) {
    if (!hash_.isEmpty()) {
        done(hash_);
        return;
    }
    rowan::secrets::read(key(), [this, done](const QString& value, const QString& error) {
        hash_ = value;
        keychainError_ = error.isEmpty() ? QString() : tr("Couldn't read the passcode from %1: %2").arg(keychainName(), error);
        if (!error.isEmpty()) qWarning("Passcode: keychain read failed: %s", qPrintable(error));
        done(value);
    });
}

QString PasscodeLock::wrongPasscode() { return tr("That isn't the passcode."); }

void PasscodeLock::check(const QString& passcode, std::function<void(bool)> done) {
    stored([passcode, done](const QString& value) { done(!value.isEmpty() && matches(passcode, value)); });
}

void PasscodeLock::enable(const QString& passcode, Done done) {
    if (passcode.size() < kMinLength) {
        done(false, tr("Use at least %1 characters.").arg(kMinLength));
        return;
    }
    const QString value = hashNew(passcode);
    rowan::secrets::write(key(), value, [this, value, done](bool ok, const QString& error) {
        if (ok) {
            hash_ = value;
            enabled_ = true;
            missing_ = false;
            QSettings().setValue(kEnabledKey, true);
            emit changed();
        } else {
            qWarning("Passcode: keychain write failed: %s", qPrintable(error));
        }
        done(ok, ok ? QString() : tr("Couldn't save the passcode in %1: %2").arg(keychainName(), error));
    });
}

void PasscodeLock::disable(const QString& current, Done done) {
    check(current, [this, done](bool right) {
        if (!right) {
            done(false, keychainError_.isEmpty() ? wrongPasscode() : keychainError_);
            return;
        }
        rowan::secrets::remove(key(), [this, done](bool ok, const QString& error) {
            // Left in the keychain, it stays on: off here but on in the keychain would
            // ask again for a passcode the user thinks is gone.
            if (!ok) {
                qWarning("Passcode: keychain remove failed: %s", qPrintable(error));
                done(false, tr("Couldn't remove the passcode from %1: %2").arg(keychainName(), error));
                return;
            }
            hash_.clear();
            enabled_ = false;
            QSettings().setValue(kEnabledKey, false);
            emit changed();
            done(true, {});
        });
    });
}

void PasscodeLock::change(const QString& current, const QString& next, Done done) {
    check(current, [this, next, done](bool right) {
        if (!right) done(false, keychainError_.isEmpty() ? wrongPasscode() : keychainError_);
        else enable(next, done);
    });
}

// Every window, and any that opens while locked, is covered. Sheets asked for
// meanwhile wait behind it and open once it's unlocked.
void PasscodeLock::lock() {
    if (!enabled_) return;
    if (!locked_) {
        locked_ = true;
        uikit::SlidePanel::setHeld(true);
        emit lockedChanged(true);
    }
    for (QWidget* window : QApplication::topLevelWidgets())
        if (window->isVisible() && !qobject_cast<LockCover*>(window)) cover(window);
    // A file picker open now isn't a Qt window, so no cover can go over it: it's
    // cancelled, as if its Cancel were pressed, and whatever asked gets no file.
    uikit::nativewindow::dismissNativeDialogs();
    // Without its keychain entry nothing could ever match, and the lock could never
    // open. Whoever can delete that entry is already signed in to this Windows
    // account, so the lock gives way, says so, and is turned off until set again.
    stored([this](const QString& value) {
        if (!locked_) return;
        if (!keychainError_.isEmpty()) {
            for (LockCover* c : covers()) c->showError(keychainError_);
            return;
        }
        if (!value.isEmpty()) return;
        qWarning("Passcode: on, but its keychain entry is missing; turning the lock off");
        missing_ = true;
        enabled_ = false;
        QSettings().setValue(kEnabledKey, false);
        emit changed();
        for (LockCover* c : covers()) c->showMissingEntry();
    });
}

void PasscodeLock::acceptMissingEntry() {
    if (!missing_ || !locked_) return;
    releaseCovers();
}

void PasscodeLock::releaseCovers() {
    locked_ = false;
    for (const QPointer<LockCover>& c : std::as_const(covers_))
        if (c) c->deleteLater();
    covers_.clear();
    for (QWidget* window : QApplication::topLevelWidgets())
        if (uikit::nativewindow::isPreviewHidden(window)) uikit::nativewindow::setPreviewHidden(window, false);
    uikit::SlidePanel::setHeld(false);
    emit lockedChanged(false);
}

void PasscodeLock::lockIfEnabled() {
    if (enabled_) lock();
}

void PasscodeLock::cover(QWidget* window) {
    if (window->windowType() == Qt::Popup || window->windowType() == Qt::ToolTip) {
        window->hide();  // menus and tooltips go; they'd show over the cover
        return;
    }
    // The taskbar thumbnail, Alt+Tab and Peek show the icon, not what's behind the
    // cover, nor the picture Windows kept of it before it was minimized.
    uikit::nativewindow::setPreviewHidden(window, true);
    for (const QPointer<LockCover>& c : std::as_const(covers_))
        if (c && c->parentWidget() == window) return;
    auto* c = new LockCover(window);
    covers_.append(c);
    c->setGeometry(window->rect());
    c->keepDotsClear();
    c->show();
    c->raise();
    c->takeFocus();
}

QList<LockCover*> PasscodeLock::covers() const {
    QList<LockCover*> out;
    for (const QPointer<LockCover>& c : covers_)
        if (c) out.append(c);
    return out;
}

void PasscodeLock::unlock(const QString& passcode, std::function<void(bool)> done) {
    check(passcode, [this, done](bool right) {
        if (right && locked_) releaseCovers();
        done(right);
    });
}

void PasscodeLock::backgrounded(const QDateTime& at) {
    away_ = at;
    if (enabled_ && !locked_) awayTimer_->start(int(qMin<qint64>(autoLock_ * kMsPerSecond, INT_MAX)));
}

void PasscodeLock::foregrounded(const QDateTime& at) {
    awayTimer_->stop();
    const bool long_ = away_.isValid() && away_.secsTo(at) >= autoLock_;
    away_ = {};
    if (enabled_ && long_) lock();
}

// Locked, nothing behind a cover takes a key, a shortcut or a click; a window that
// shows meanwhile is covered too.
bool PasscodeLock::eventFilter(QObject* watched, QEvent* event) {
    if (!locked_) return QObject::eventFilter(watched, event);
    auto* widget = qobject_cast<QWidget*>(watched);
    const auto insideCover = [](QWidget* w) {
        for (; w; w = w->parentWidget())
            if (qobject_cast<LockCover*>(w)) return true;
        return false;
    };
    switch (event->type()) {
    case QEvent::Show:
        if (widget && widget->isWindow() && !insideCover(widget)) QTimer::singleShot(0, this, [this, w = QPointer<QWidget>(widget)] {
            if (w && locked_ && w->isVisible()) cover(w);
        });
        [[fallthrough]];
    case QEvent::ZOrderChange:
        // Something raised itself in a covered window, like a sheet that was already
        // sliding: the cover goes back on top.
        if (widget && !widget->isWindow() && !insideCover(widget))
            for (const QPointer<LockCover>& c : std::as_const(covers_))
                if (c && c->parentWidget() == widget->parentWidget())
                    QTimer::singleShot(0, c, [c] {
                        if (c) c->raise();
                    });
        break;
    case QEvent::FocusIn:
        // Whatever took the focus behind a cover gives it back to the passcode.
        if (widget && !insideCover(widget))
            for (const QPointer<LockCover>& c : std::as_const(covers_))
                if (c && c->parentWidget() == widget->window())
                    QTimer::singleShot(0, c, [c] {
                        if (c) c->takeFocus();
                    });
        break;
    case QEvent::Shortcut:
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
    case QEvent::ContextMenu:
        if (widget && !insideCover(widget)) {
            QWidget* dots = dotsOf(widget->window());
            const bool onDots = dots && (widget == dots || dots->isAncestorOf(widget));
            if (!onDots || event->type() == QEvent::Wheel || event->type() == QEvent::ContextMenu) return true;
        }
        if (!widget && event->type() == QEvent::Shortcut) return true;  // a QAction's
        break;
    default: break;
    }
    return QObject::eventFilter(watched, event);
}

LockCover::LockCover(QWidget* window) : QWidget(window) {
    setObjectName(QStringLiteral("LockCover"));
    setAttribute(Qt::WA_NoMousePropagation);
    window->installEventFilter(this);
    if (QWidget* dots = dotsOf(window)) dots->installEventFilter(this);
    auto* card = new QWidget(this);
    card->setFixedWidth(kCardWidth);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(metric::s8);
    auto* icon = new QLabel(card);
    icon->setObjectName(QStringLiteral("LockAppIcon"));
    icon->setPixmap(appIcon().pixmap(QSize(kAppIcon, kAppIcon), devicePixelRatioF()));
    icon->setAlignment(Qt::AlignCenter);
    title_ = new QLabel(tr("Rowan is locked"), card);
    title_->setFont(uikit::font(FontRole::Title));
    title_->setAlignment(Qt::AlignCenter);
    field_ = new QLineEdit(card);
    field_->setObjectName(QStringLiteral("PasscodeField"));
    field_->setEchoMode(QLineEdit::Password);
    field_->setPlaceholderText(tr("Passcode"));
    field_->setAccessibleName(tr("Passcode"));
    error_ = new QLabel(PasscodeLock::wrongPasscode(), card);
    error_->setProperty("role", "danger");
    error_->setAlignment(Qt::AlignCenter);
    error_->setWordWrap(true);
    error_->hide();
    unlock_ = new QPushButton(tr("Unlock"), card);
    unlock_->setObjectName(QStringLiteral("UnlockButton"));
    unlock_->setProperty("primary", true);
    unlock_->setEnabled(false);
    layout->addWidget(icon);
    layout->addWidget(title_);
    layout->addSpacing(metric::s4);
    layout->addWidget(field_);
    layout->addWidget(error_);
    layout->addWidget(unlock_);
    auto* outer = new QVBoxLayout(this);
    outer->addStretch(1);  // a third of the way down, as a login sits
    outer->addWidget(card, 0, Qt::AlignHCenter);
    outer->addStretch(2);
    connect(field_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (PasscodeLock::instance().keychainError().isEmpty()) error_->hide();
        unlock_->setEnabled(!text.isEmpty());
    });
    connect(field_, &QLineEdit::returnPressed, this, &LockCover::tryUnlock);
    connect(unlock_, &QPushButton::clicked, this, &LockCover::tryUnlock);
}

void LockCover::tryUnlock() {
    if (missing_) {
        PasscodeLock::instance().acceptMissingEntry();
        return;
    }
    if (field_->text().isEmpty()) return;
    unlock_->setEnabled(false);
    QPointer<LockCover> self(this);
    PasscodeLock::instance().unlock(field_->text(), [self](bool unlocked) {
        if (!self || unlocked) return;
        self->field_->clear();
        // A keychain that can't be read says why, rather than blaming the passcode.
        const QString why = PasscodeLock::instance().keychainError();
        self->error_->setText(why.isEmpty() ? PasscodeLock::wrongPasscode() : why);
        self->error_->show();
        self->field_->setFocus();
    });
}

void LockCover::showMissingEntry() {
    missing_ = true;
    title_->setText(tr("Passcode turned off"));
    error_->setProperty("role", "secondary");
    error_->setText(tr("Rowan's passcode is missing from %1, so it can't be checked. The lock is off now; "
                       "set a new passcode in Settings > Security.")
                        .arg(keychainName()));
    error_->style()->unpolish(error_);
    error_->style()->polish(error_);
    error_->show();
    field_->hide();
    unlock_->setText(tr("Continue"));
    unlock_->setEnabled(true);
    unlock_->setFocus();
}

void LockCover::takeFocus() {
    if (field_->isVisibleTo(this)) field_->setFocus(Qt::OtherFocusReason);
    else unlock_->setFocus(Qt::OtherFocusReason);
}

void LockCover::showError(const QString& text) {
    error_->setText(text);
    error_->show();
}

void LockCover::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), uikit::color(Token::BgWindow));
}

// The cover keeps the window's whole size, all but the window's dots.
bool LockCover::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
        raise();
        keepDotsClear();
    }
    if (watched == dotsOf(parentWidget()) && (event->type() == QEvent::Move || event->type() == QEvent::Resize))
        keepDotsClear();
    return QWidget::eventFilter(watched, event);
}

void LockCover::keepDotsClear() {
    QWidget* dots = dotsOf(parentWidget());
    if (!dots || !dots->isVisible()) {
        clearMask();
        return;
    }
    const QRect at(dots->mapTo(parentWidget(), QPoint(0, 0)), dots->size());
    setMask(QRegion(rect()) - QRegion(at));
}
