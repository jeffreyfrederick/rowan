#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

// Lucide icons, tinted on demand and drawn at a 1.5 px stroke at any size.
namespace uikit::icons {

QPixmap pixmap(const QString& name, int size, const QColor& color, qreal dpr);
QIcon icon(const QString& name, const QColor& color, int size = 16);

}  // namespace uikit::icons
