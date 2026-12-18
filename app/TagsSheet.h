#pragma once

#include "uikit/SlidePanel.h"

class QLineEdit;
class QVBoxLayout;

// Add/Remove Tags…: every tag with its color, which can change; built-in
// ones can go back to their own color; any can be removed, and a new one added.
class TagsSheet : public uikit::SlidePanel {
    Q_OBJECT
public:
    explicit TagsSheet(uikit::FramelessWindow* host);
    void present();
    QLineEdit* nameField() const { return name_; }
    QString note() const;

signals:
    void changed();  // a tag added, removed or recolored: lists fill again

private:
    void fill();
    void add();

    QWidget* list_;
    QVBoxLayout* rows_;
    QLineEdit* name_;
    class QLabel* note_ = nullptr;  // why Add did nothing
};
