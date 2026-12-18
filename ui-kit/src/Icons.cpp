#include "uikit/Icons.h"

#include <QFile>
#include <QHash>
#include <QPainter>
#include <QPixmapCache>
#include <QSvgRenderer>

namespace uikit::icons {
namespace {

constexpr qreal kViewBox = 24.0;
constexpr qreal kStrokePx = 1.5;

QByteArray loadSvg(const QString& name) {
    static QHash<QString, QByteArray> cache;
    auto it = cache.find(name);
    if (it != cache.end()) return *it;
    QFile file(QStringLiteral(":/uikit/icons/%1.svg").arg(name));
    const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    Q_ASSERT_X(!data.isEmpty(), "uikit::icons", "unknown icon");
    cache.insert(name, data);
    return data;
}

}  // namespace

QPixmap pixmap(const QString& name, int size, const QColor& color, qreal dpr) {
    const QString key = QStringLiteral("uikit:%1:%2:%3:%4")
                            .arg(name)
                            .arg(size)
                            .arg(color.rgba(), 0, 16)
                            .arg(dpr);
    QPixmap pm;
    if (QPixmapCache::find(key, &pm)) return pm;

    QByteArray svg = loadSvg(name);
    svg.replace("currentColor", color.name(QColor::HexRgb).toLatin1());
    const qreal stroke = kStrokePx * kViewBox / size;
    svg.replace("stroke-width=\"2\"", "stroke-width=\"" + QByteArray::number(stroke) + "\"");

    pm = QPixmap(QSize(size, size) * dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(color.alphaF());
    QSvgRenderer renderer(svg);
    renderer.render(&painter, QRectF(0, 0, pm.width(), pm.height()));
    painter.end();
    pm.setDevicePixelRatio(dpr);
    QPixmapCache::insert(key, pm);
    return pm;
}

QIcon icon(const QString& name, const QColor& color, int size) {
    QIcon result;
    for (const qreal dpr : {1.0, 1.25, 1.5, 2.0}) result.addPixmap(pixmap(name, size, color, dpr));
    return result;
}

}  // namespace uikit::icons
