#pragma once

#include <QPointer>
#include <QWidget>

class QBuffer;
class QLabel;
class QPdfDocument;
class QPdfView;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTreeWidget;

namespace uikit {
class FramelessWindow;
class IconButton;
class SegmentedControl;
}

// What Quick Look shows: one cell, larger. JSON reads as text or as a tree; bytes
// as an image when they are one, or as hex to edit.
class QuickLookContent : public QWidget {
    Q_OBJECT
public:
    struct Cell {
        QString column;
        QString type;
        QString value;  // a null QString is NULL
        bool editable = false;
        bool json = false;
        bool bytea = false;
    };

    explicit QuickLookContent(QWidget* parent = nullptr);
    void setCell(const Cell& cell);
    const Cell& cell() const { return cell_; }
    QString text() const;
    QPlainTextEdit* editor() const { return editor_; }
    QTreeWidget* tree() const { return tree_; }
    uikit::SegmentedControl* views() const { return views_; }
    QLabel* preview() const { return preview_; }
    QPdfView* pdfView() const { return pdfView_; }
    QPdfDocument* pdf() const { return pdf_; }
    QPushButton* saveButton() const { return save_; }
    QString kind() const;  // "image", "pdf", or empty, for bytes

    // Bytes as Postgres writes bytea: \x then hex.
    static QByteArray bytesOf(const QString& value);

signals:
    void saved(const QString& value);
    void closeRequested();
    void windowRequested();

protected:
    // Ctrl+Shift+O is Open in Window here, ahead of the window's New SQL Viewer.
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void showView(int index);
    void fillTree();

    Cell cell_;
    QLabel* title_;
    uikit::SegmentedControl* views_;
    uikit::IconButton* window_;
    QStackedWidget* stack_;
    QPlainTextEdit* editor_;
    QTreeWidget* tree_;
    QLabel* preview_;
    QPdfView* pdfView_;
    QPdfDocument* pdf_;
    QBuffer* pdfBytes_;
    QPushButton* pretty_;
    QPushButton* minify_;
    QPushButton* addFile_;
    QPushButton* saveAs_;
    QPushButton* save_;
};

// The popover: a card over the window by the cell, gone on Esc or a click outside.
class QuickLook : public QWidget {
    Q_OBJECT
public:
    explicit QuickLook(uikit::FramelessWindow* host);

    void open(const QuickLookContent::Cell& cell, const QRect& near);
    void close();
    bool isOpen() const { return open_; }
    QuickLookContent* content() const { return content_; }
    // Open in Window moves the cell to a window of its own, which outlives the popover.
    uikit::FramelessWindow* window() const { return window_; }

signals:
    void saved(const QString& value);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QRect cardRect() const;
    void place();
    void moveToWindow();

    uikit::FramelessWindow* host_;
    QuickLookContent* content_;
    QPointer<uikit::FramelessWindow> window_;
    QRect near_;
    bool open_ = false;
};
