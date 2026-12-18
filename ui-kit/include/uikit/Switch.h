#pragma once

#include <QAbstractButton>

class QVariantAnimation;

namespace uikit {

// macOS-style toggle; the knob eases between ends and the track fades to accent.
class Switch : public QAbstractButton {
    Q_OBJECT
public:
    explicit Switch(QWidget* parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void checkStateSet() override;
    void nextCheckState() override;

private:
    void animate();

    QVariantAnimation* slide_;
    qreal position_ = 0;
};

}  // namespace uikit
