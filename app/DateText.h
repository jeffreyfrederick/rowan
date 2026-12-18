#pragma once

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>

// One way to show a moment across the app: the locale's short date and time
// ("11/8/2026 3:46 PM"), in local time, as History and Notifications show it.
namespace datetext {

inline QString shortDateTime(const QDateTime& at) { return QLocale().toString(at.toLocalTime(), QLocale::ShortFormat); }

inline QString shortTime(const QDateTime& at) { return QLocale().toString(at.toLocalTime().time(), QLocale::ShortFormat); }

// A day's header over a list of past runs: Today, Yesterday, the weekday for the
// rest of the week, then the date.
inline QString dayLabel(const QDate& day, const QDate& today = QDate::currentDate()) {
    constexpr int kWeek = 7;
    const qint64 ago = day.daysTo(today);
    if (ago == 0) return QCoreApplication::translate("datetext", "Today");
    if (ago == 1) return QCoreApplication::translate("datetext", "Yesterday");
    if (ago > 1 && ago < kWeek) return QLocale().dayName(day.dayOfWeek(), QLocale::LongFormat);
    return QLocale().toString(day, QLocale::ShortFormat);
}

// A timestamptz as the server sends it ("2026-11-06 10:03:00.5+00") read as a
// moment; invalid for anything else, like a plain timestamp or infinity.
inline QDateTime fromServer(const QString& text) {
    static const QRegularExpression stamp(
        QStringLiteral(R"(^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)(?:\.\d+)?([+-])(\d\d)(?::(\d\d))?(?::(\d\d))?$)"));
    const QRegularExpressionMatch m = stamp.match(text);
    if (!m.hasMatch()) return {};
    QDateTime at = QDateTime::fromString(m.captured(1), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const int offset = (m.captured(2) == u"-" ? -1 : 1) *
                       (m.captured(3).toInt() * 3600 + m.captured(4).toInt() * 60 + m.captured(5).toInt());
    at.setTimeZone(QTimeZone::fromSecondsAheadOfUtc(offset));
    return at;
}

// The server's timestamptz in the app's form, or the text as it came.
inline QString shortFromServer(const QString& text) {
    const QDateTime at = fromServer(text);
    return at.isValid() ? shortDateTime(at) : text;
}

}  // namespace datetext
