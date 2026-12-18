#include "QuickLook.h"

#include <QAction>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QBuffer>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>

#include "GridDelegate.h"
#include "RowDetail.h"
#include "uikit/FramelessWindow.h"
#include "uikit/IconButton.h"
#include "uikit/SegmentedControl.h"
#include "uikit/StatusBar.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

// Big enough to read a document, small enough to stay by its cell.
constexpr QSize kCardSize(560, 420);
constexpr QSize kWindowSize(720, 560);
constexpr qint64 kMaxFileBytes = 64 * 1024 * 1024;
constexpr int kSettleMs = 300;  // how long a long text takes to lay out on opening
enum View { ViewText, ViewTree, ViewPreview };

QTreeWidgetItem* treeItem(const QString& key, const QJsonValue& value) {
    auto* item = new QTreeWidgetItem({key});
    switch (value.type()) {
    case QJsonValue::Object: {
        const QJsonObject object = value.toObject();
        item->setText(1, QObject::tr("{%1}").arg(object.size()));
        for (auto it = object.begin(); it != object.end(); ++it) item->addChild(treeItem(it.key(), it.value()));
        break;
    }
    case QJsonValue::Array: {
        const QJsonArray array = value.toArray();
        item->setText(1, QObject::tr("[%1]").arg(array.size()));
        for (int i = 0; i < array.size(); ++i) item->addChild(treeItem(QString::number(i), array[i]));
        break;
    }
    case QJsonValue::String: item->setText(1, value.toString()); break;
    case QJsonValue::Double: item->setText(1, QString::number(value.toDouble(), 'g', 17)); break;
    case QJsonValue::Bool: item->setText(1, value.toBool() ? QStringLiteral("true") : QStringLiteral("false")); break;
    default: item->setText(1, QStringLiteral("null")); break;
    }
    return item;
}

}  // namespace

QByteArray QuickLookContent::bytesOf(const QString& value) {
    if (!value.startsWith(QLatin1String("\\x"))) return value.toUtf8();
    return QByteArray::fromHex(value.mid(2).toLatin1());
}

QuickLookContent::QuickLookContent(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("QuickLookContent"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::popoverPadding, metric::popoverPadding, metric::popoverPadding, metric::popoverPadding);
    layout->setSpacing(metric::s8);

    auto* head = new QHBoxLayout;
    head->setSpacing(metric::s8);
    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::Title));
    views_ = new uikit::SegmentedControl({tr("Raw"), tr("Tree")}, this);
    views_->setObjectName(QStringLiteral("QuickLookViews"));
    window_ = new uikit::IconButton(QStringLiteral("external-link"), tr("Open in Window (Ctrl+Shift+O)"), this);
    window_->setObjectName(QStringLiteral("QuickLookWindow"));
    auto* close = new uikit::IconButton(QStringLiteral("x"), tr("Close (Esc)"), this);
    head->addWidget(title_, 1);
    head->addWidget(views_);
    head->addWidget(window_);
    head->addWidget(close);
    layout->addLayout(head);

    stack_ = new QStackedWidget(this);
    editor_ = new QPlainTextEdit(stack_);
    editor_->setObjectName(QStringLiteral("QuickLookEditor"));
    editor_->setFont(uikit::font(FontRole::Data));
    editor_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    editor_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    tree_ = new QTreeWidget(stack_);
    tree_->setObjectName(QStringLiteral("QuickLookTree"));
    tree_->setHeaderLabels({tr("Key"), tr("Value")});
    tree_->setFont(uikit::font(FontRole::Data));
    tree_->setFrameShape(QFrame::NoFrame);
    preview_ = new QLabel(stack_);
    preview_->setObjectName(QStringLiteral("QuickLookPreview"));
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setProperty("role", "secondary");
    pdf_ = new QPdfDocument(this);
    pdfBytes_ = new QBuffer(this);
    pdfView_ = new QPdfView(stack_);
    pdfView_->setObjectName(QStringLiteral("QuickLookPdf"));
    pdfView_->setDocument(pdf_);
    pdfView_->setPageMode(QPdfView::PageMode::MultiPage);
    pdfView_->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    pdfView_->setPageSpacing(metric::s8);
    pdfView_->setFrameShape(QFrame::NoFrame);
    // Around the pages: the sidebar's color, not the view's own grey (it fills with Dark).
    const auto tintPdf = [this] {
        QPalette palette = pdfView_->palette();
        palette.setColor(QPalette::Dark, uikit::color(Token::BgSidebar));
        pdfView_->setPalette(palette);
    };
    tintPdf();
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, tintPdf);
    stack_->addWidget(editor_);
    stack_->addWidget(tree_);
    stack_->addWidget(preview_);
    stack_->addWidget(pdfView_);
    layout->addWidget(stack_, 1);

    auto* foot = new QHBoxLayout;
    foot->setSpacing(metric::s4);
    const auto button = [this](const QString& text, const char* name) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        return b;
    };
    pretty_ = button(tr("PRETTY"), "QuickLookPretty");
    minify_ = button(tr("MINIFY"), "QuickLookMinify");
    addFile_ = button(tr("Add a File…"), "QuickLookAddFile");
    saveAs_ = button(tr("Save As…"), "QuickLookSaveAs");
    auto* cancel = button(tr("Cancel"), "QuickLookCancel");
    save_ = button(tr("Save"), "QuickLookSave");
    save_->setProperty("primary", true);
    foot->addWidget(pretty_);
    foot->addWidget(minify_);
    foot->addWidget(addFile_);
    foot->addWidget(saveAs_);
    foot->addStretch();
    foot->addWidget(cancel);
    foot->addWidget(save_);
    layout->addLayout(foot);

    connect(views_, &uikit::SegmentedControl::currentChanged, this, &QuickLookContent::showView);
    connect(close, &uikit::IconButton::clicked, this, &QuickLookContent::closeRequested);
    connect(cancel, &QPushButton::clicked, this, &QuickLookContent::closeRequested);
    connect(window_, &uikit::IconButton::clicked, this, &QuickLookContent::windowRequested);
    connect(pretty_, &QPushButton::clicked, this, [this] {
        if (const QString nice = RowDetail::pretty(editor_->toPlainText()); !nice.isEmpty()) editor_->setPlainText(nice);
    });
    connect(minify_, &QPushButton::clicked, this, [this] {
        if (const QString small = RowDetail::minified(editor_->toPlainText()); !small.isEmpty()) editor_->setPlainText(small);
    });
    connect(addFile_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Add a File"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFileBytes) return;
        const QByteArray bytes = file.readAll();
        editor_->setPlainText(cell_.bytea ? QStringLiteral("\\x") + QString::fromLatin1(bytes.toHex()) : QString::fromUtf8(bytes));
        if (cell_.bytea) {
            cell_.value = editor_->toPlainText();
            showView(views_->currentIndex());
        }
    });
    connect(saveAs_, &QPushButton::clicked, this, [this] {
        const QString suffix = kind() == u"image" ? QStringLiteral(".png") : kind() == u"pdf" ? QStringLiteral(".pdf") : QString();
        const QString path = QFileDialog::getSaveFileName(this, tr("Save As"), cell_.column + suffix);
        if (path.isEmpty()) return;
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) file.write(bytesOf(editor_->toPlainText()));
    });
    connect(save_, &QPushButton::clicked, this, [this] { emit saved(text()); });
}

QString QuickLookContent::kind() const {
    if (!cell_.bytea || cell_.value.isNull()) return {};
    const QByteArray bytes = bytesOf(cell_.value);
    if (bytes.startsWith("%PDF")) return QStringLiteral("pdf");
    if (!QImage::fromData(bytes).isNull()) return QStringLiteral("image");
    return {};
}

namespace {
bool isOpenInWindow(const QKeyEvent* key) {
    return key->key() == Qt::Key_O && key->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier);
}
}  // namespace

bool QuickLookContent::event(QEvent* event) {
    if (event->type() == QEvent::ShortcutOverride && isOpenInWindow(static_cast<QKeyEvent*>(event))) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void QuickLookContent::keyPressEvent(QKeyEvent* event) {
    if (isOpenInWindow(event)) {
        emit windowRequested();
        return;
    }
    QWidget::keyPressEvent(event);
}

void QuickLookContent::setCell(const Cell& cell) {
    cell_ = cell;
    title_->setText(QStringLiteral("%1  <span style='color:%2'>%3</span>")
                        .arg(cell.column.toHtmlEscaped(), uikit::cssColor(Token::TextTertiary), cell.type.toHtmlEscaped()));
    title_->setTextFormat(Qt::RichText);
    QString shown = cell.value;
    if (cell.json && GridOptions::instance().autoPrettyJson())
        if (const QString nice = RowDetail::pretty(cell.value); !nice.isEmpty()) shown = nice;
    editor_->setPlainText(shown);
    editor_->setPlaceholderText(cell.value.isNull() ? QStringLiteral("NULL") : QString());
    editor_->setReadOnly(!cell.editable);
    // JSON: Raw or Tree. Bytes: Hex, and Preview when they're an image or a PDF.
    const QString what = kind();
    views_->setVisible(cell.json || !what.isEmpty());
    views_->blockSignals(true);
    if (cell.json) {
        views_->setItems({tr("Raw"), tr("Tree")});
        views_->setCurrentIndex(0);
    } else if (!what.isEmpty()) {
        views_->setItems({tr("Preview"), tr("Hex")});
        views_->setCurrentIndex(0);
    }
    views_->blockSignals(false);
    pretty_->setVisible(cell.json);
    minify_->setVisible(cell.json);
    pretty_->setEnabled(cell.editable || cell.json);
    addFile_->setVisible(cell.editable);
    saveAs_->setVisible(cell.bytea && !cell.value.isNull());
    save_->setVisible(cell.editable);
    showView(views_->isVisible() ? views_->currentIndex() : 0);
}

QString QuickLookContent::text() const {
    const QString typed = editor_->toPlainText();
    if (typed.isEmpty() && cell_.value.isNull()) return {};  // left empty, still NULL
    return typed;
}

void QuickLookContent::showView(int index) {
    if (cell_.json) {
        if (index == 1) fillTree();
        stack_->setCurrentWidget(index == 1 ? static_cast<QWidget*>(tree_) : editor_);
        return;
    }
    const QString what = kind();
    if (!what.isEmpty() && index == 0) {
        const QByteArray bytes = bytesOf(cell_.value);
        if (what == u"image") {
            const QImage image = QImage::fromData(bytes);
            const QSize room = stack_->size().isEmpty() ? kCardSize / 2 : stack_->size();
            // Scaled in device pixels, so it stays sharp on a high-DPI screen.
            const qreal dpr = devicePixelRatioF();
            QPixmap shown = QPixmap::fromImage(image.scaled(room * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            shown.setDevicePixelRatio(dpr);
            preview_->setPixmap(shown);
            preview_->setToolTip(tr("%1 × %2").arg(image.width()).arg(image.height()));
            stack_->setCurrentWidget(preview_);
            return;
        }
        // A PDF, every page, scrolling, as wide as the card.
        pdf_->close();
        pdfBytes_->close();
        pdfBytes_->setData(bytes);
        pdfBytes_->open(QIODevice::ReadOnly);
        pdf_->load(pdfBytes_);
        pdfView_->setToolTip(tr("PDF, %1").arg(QLocale().formattedDataSize(bytes.size())));
        stack_->setCurrentWidget(pdfView_);
        return;
    }
    stack_->setCurrentWidget(editor_);
}

void QuickLookContent::fillTree() {
    tree_->clear();
    const QJsonDocument doc = QJsonDocument::fromJson(editor_->toPlainText().toUtf8());
    if (doc.isNull()) {
        tree_->addTopLevelItem(new QTreeWidgetItem({tr("Not valid JSON")}));
        return;
    }
    QTreeWidgetItem* root = treeItem(doc.isArray() ? tr("array") : tr("object"),
                                     doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()));
    tree_->addTopLevelItem(root);
    tree_->expandToDepth(1);
    tree_->resizeColumnToContents(0);
}

QuickLook::QuickLook(uikit::FramelessWindow* host) : QWidget(host), host_(host), content_(new QuickLookContent(this)) {
    setObjectName(QStringLiteral("QuickLook"));
    hide();
    host->installEventFilter(this);
    connect(content_, &QuickLookContent::closeRequested, this, &QuickLook::close);
    connect(content_, &QuickLookContent::saved, this, [this](const QString& value) {
        emit saved(value);
        close();
    });
    connect(content_, &QuickLookContent::windowRequested, this, &QuickLook::moveToWindow);
}

void QuickLook::open(const QuickLookContent::Cell& cell, const QRect& near) {
    near_ = near;
    content_->setCell(cell);
    open_ = true;
    place();
    show();
    raise();
    content_->editor()->setFocus();
    // Long text opens at its top, the caret there too, with the scrollbar showing for a
    // moment. Once laid out at the card's size: the resize can scroll it a line or two in.
    QPlainTextEdit* editor = content_->editor();
    editor->moveCursor(QTextCursor::Start);
    const auto toTop = [editor = QPointer<QPlainTextEdit>(editor)] {
        if (!editor) return;
        editor->verticalScrollBar()->setValue(editor->verticalScrollBar()->minimum());
        editor->horizontalScrollBar()->setValue(editor->horizontalScrollBar()->minimum());
        uikit::revealScrollBar(editor->verticalScrollBar());
    };
    toTop();
    QTimer::singleShot(0, editor, toTop);
    // The text lays out in passes; the first range that scrolls gets the same.
    auto settled = std::make_shared<QMetaObject::Connection>();
    *settled = connect(editor->verticalScrollBar(), &QScrollBar::rangeChanged, editor, [settled, toTop](int, int maximum) {
        if (maximum <= 0) return;
        QObject::disconnect(*settled);
        toTop();
    });
    QTimer::singleShot(kSettleMs, editor, [settled] { QObject::disconnect(*settled); });  // not past opening
}

void QuickLook::close() {
    if (!open_) return;
    open_ = false;
    hide();
    if (QWidget* parent = parentWidget()) parent->setFocus();
}

// By the cell: below it when there's room, else above, kept inside the window.
QRect QuickLook::cardRect() const {
    const QSize size(qMin(kCardSize.width(), width() - 2 * metric::s12), qMin(kCardSize.height(), height() - 2 * metric::s12));
    const QPoint below = near_.bottomLeft() - QPoint(0, host_->titleBarBottom()) + QPoint(0, metric::s4);
    QPoint at = below;
    if (at.y() + size.height() > height() - metric::s12) at.setY(near_.top() - host_->titleBarBottom() - size.height() - metric::s4);
    at.setX(qBound(metric::s12, at.x(), width() - size.width() - metric::s12));
    at.setY(qBound(metric::s12, at.y(), height() - size.height() - metric::s12));
    return {at, size};
}

void QuickLook::place() {
    setGeometry(host_->rect().adjusted(0, host_->titleBarBottom(), 0, 0));
    content_->setGeometry(cardRect());
}

void QuickLook::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(cardRect()).adjusted(0.5, 0.5, -0.5, -0.5);
    uikit::paintSoftShadow(&p, body, metric::radiusPopover);
    p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
    p.setBrush(uikit::color(Token::BgElevated));
    p.drawRoundedRect(body, metric::radiusPopover, metric::radiusPopover);
}

void QuickLook::mousePressEvent(QMouseEvent* event) {
    if (!cardRect().contains(event->position().toPoint())) close();
}

void QuickLook::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool QuickLook::eventFilter(QObject* watched, QEvent* event) {
    if (watched == host_ && event->type() == QEvent::Resize && open_) place();
    return QWidget::eventFilter(watched, event);
}

// Its own window, resizable, that saves into the same cell.
void QuickLook::moveToWindow() {
    const QuickLookContent::Cell cell = content_->cell();
    QString typed = content_->editor()->toPlainText();
    close();
    if (window_) window_->close();
    auto* window = new uikit::FramelessWindow;
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setObjectName(QStringLiteral("QuickLookWindow"));
    window->setWindowTitle(cell.column);
    window->statusBar()->hide();
    auto* content = new QuickLookContent(window);
    content->setCell(cell);
    content->editor()->setPlainText(typed);
    window->setContent(content);
    window->resize(kWindowSize);
    connect(content, &QuickLookContent::closeRequested, window, &QWidget::close);
    connect(content, &QuickLookContent::saved, this, [this, window](const QString& value) {
        emit saved(value);
        window->close();
    });
    window_ = window;
    window->show();
}
