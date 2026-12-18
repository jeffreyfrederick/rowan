#pragma once

#include <QLocale>
#include <QString>

// A count with its noun, singular for exactly one: counted(n, tr("1 row"), tr("%1 rows")).
// many takes the number with the locale's separators.
inline QString counted(qint64 n, const QString& one, const QString& many) {
    return n == 1 ? one : many.arg(QLocale().toString(n));
}
