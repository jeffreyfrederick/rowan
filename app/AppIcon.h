#pragma once

#include <QIcon>

// Rowan's tree, at every size the resources carry, so Qt picks a sharp one.
inline QIcon appIcon() {
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256, 512})
        icon.addFile(QStringLiteral(":/rowan/icons/rowan-%1.png").arg(size), QSize(size, size));
    return icon;
}
