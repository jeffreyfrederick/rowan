#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

class LockCover;

// The passcode: asked for at launch and after Rowan has been away for a
// while. Locked, every window is covered and takes no input; workers keep running.
// Only a salted PBKDF2-SHA256 hash of the passcode is kept, in the OS keychain.
class PasscodeLock : public QObject {
    Q_OBJECT
public:
    using Done = std::function<void(bool ok, const QString& error)>;

    static PasscodeLock& instance();

    bool isEnabled() const { return enabled_; }
    // Seconds in the background before it locks: 1 minute, 5 minutes, 1 hour, 5 hours.
    static QList<int> autoLockChoices() { return {60, 300, 3600, 18000}; }
    int autoLockSeconds() const { return autoLock_; }
    void setAutoLockSeconds(int seconds);

    // Turning it on keeps the new passcode's hash; off and Change want the current one.
    // A keychain failure comes back as the error, worded for the user; a wrong
    // passcode as wrongPasscode().
    void enable(const QString& passcode, Done done);
    void disable(const QString& current, Done done);
    void change(const QString& current, const QString& next, Done done);
    void check(const QString& passcode, std::function<void(bool matches)> done);
    static QString wrongPasscode();
    // Why the last keychain read failed, or empty.
    QString keychainError() const { return keychainError_; }

    bool isLocked() const { return locked_; }
    void lock();
    void unlock(const QString& passcode, std::function<void(bool unlocked)> done);
    // Locks now when on, as at launch.
    void lockIfEnabled();
    // The lock was on but its keychain entry is gone, so nothing could ever match:
    // the lock turns itself off and the cover says so. Continue lets the user in.
    bool isEntryMissing() const { return missing_; }
    void acceptMissingEntry();
    // The next check reads the keychain again, as at launch.
    void forgetCachedHash() { hash_.clear(); }

    // Where the app went and when it came back; away long enough locks.
    void backgrounded(const QDateTime& at);
    void foregrounded(const QDateTime& at);

    // "pbkdf2-sha256$iterations$salt$hash", the salt and hash in base64.
    static QString hash(const QString& passcode, const QByteArray& salt, int iterations);
    static QString hashNew(const QString& passcode);
    static bool matches(const QString& passcode, const QString& stored);
    static constexpr int kMinLength = 4;

    QList<LockCover*> covers() const;

signals:
    void changed();
    void lockedChanged(bool locked);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    PasscodeLock();
    void cover(QWidget* window);
    void stored(std::function<void(const QString& hash)> done);
    void releaseCovers();
    QString key() const;

    bool enabled_ = false;
    int autoLock_ = 300;
    bool locked_ = false;
    bool missing_ = false;
    QString hash_;  // what's in the keychain, once read
    QString keychainError_;
    QDateTime away_;
    QTimer* awayTimer_;
    QList<QPointer<LockCover>> covers_;
};

// What a locked window shows instead: the lock, and a field for the passcode.
class LockCover : public QWidget {
    Q_OBJECT
public:
    explicit LockCover(QWidget* window);
    QLineEdit* field() const { return field_; }
    void takeFocus();  // the passcode field, or Continue when there's none
    QLabel* error() const { return error_; }
    QPushButton* unlockButton() const { return unlock_; }
    void tryUnlock();
    // In place of the field: the passcode's keychain entry is gone, and why that
    // turned the lock off.
    void showMissingEntry();
    void showError(const QString& text);
    void keepDotsClear();  // the window's dots stay in view and take clicks

protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QLineEdit* field_;
    QLabel* title_;
    QLabel* error_;
    QPushButton* unlock_;
    bool missing_ = false;
};
