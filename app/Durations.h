#pragma once

#include <QCoreApplication>
#include <QLocale>
#include <QString>

// How long something took, for people: "<1 ms" rather than "0 ms", which reads
// as if nothing ran.
inline QString durationText(qint64 ms) {
    if (ms < 1) return QCoreApplication::translate("Duration", "<1 ms");
    return QCoreApplication::translate("Duration", "%1 ms").arg(QLocale().toString(ms));
}
