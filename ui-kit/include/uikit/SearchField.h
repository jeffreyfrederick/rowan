#pragma once

#include <QLineEdit>

namespace uikit {

// Rounded field with a leading search icon, sized for the title bar.
class SearchField : public QLineEdit {
    Q_OBJECT
public:
    explicit SearchField(QWidget* parent = nullptr);

protected:
    void changeEvent(QEvent* event) override;

private:
    void refreshIcon();

    QAction* iconAction_;
};

}  // namespace uikit
