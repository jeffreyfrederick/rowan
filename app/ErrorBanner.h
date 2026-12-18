#pragma once

#include <QWidget>

class QLabel;

// A failed statement, above its results: an icon, the message, and the server's
// DETAIL and HINT under it. Selectable, so the text can be copied into a search.
class ErrorBanner : public QWidget {
    Q_OBJECT
public:
    explicit ErrorBanner(QWidget* parent = nullptr);

    void showError(const QString& title, const QString& detail = {}, const QString& hint = {}, const QString& code = {});
    void clear();
    QString title() const;
    QString details() const;  // detail and hint, as shown

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void refreshIcon();

    QLabel* icon_;
    QLabel* title_;
    QLabel* body_;
    QLabel* code_;
};
