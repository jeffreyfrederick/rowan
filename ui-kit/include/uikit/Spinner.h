#pragma once

#include <QElapsedTimer>
#include <QWidget>

class QTimer;

namespace uikit {

// Work in progress with no known end: an arc that swirls around a faint ring,
// growing and shrinking as it turns. It animates only while shown.
class Spinner : public QWidget {
    Q_OBJECT
public:
    explicit Spinner(QWidget* parent = nullptr);

    QSize sizeHint() const override;
    bool isSpinning() const;
    // Where the arc is, as of now: its start angle and length in degrees.
    qreal headAngle() const;
    qreal arcSpan() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    qreal elapsedSeconds() const;

    QTimer* frame_;
    QElapsedTimer clock_;
};

}  // namespace uikit
