#include "MetricsBoard.h"
#include "Counted.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QTimeZone>
#include <QUuid>
#include <QVBoxLayout>

#include "ChartSpec.h"
#include "GeneralOptions.h"
#include "GridDelegate.h"
#include "ConnectionTags.h"
#include "QuerySheets.h"
#include "Jobs.h"
#include "ProfileStore.h"
#include "ResultChart.h"
#include "SqlEditor.h"
#include "SqlScript.h"
#include "WelcomeWindow.h"
#include "uikit/FramelessWindow.h"
#include "uikit/GridHeader.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/SlidePanel.h"
#include "uikit/Theme.h"
#include "uikit/Style.h"

using rowan::Session;
using uikit::FontRole;
using uikit::Token;
namespace m = rowan::metrics;
namespace metric = uikit::metric;

namespace {

constexpr int kSaveDelayMs = 400;
constexpr int kTickMs = 1000;            // the refresh clock; the shortest interval is a second
constexpr int kListWidth = metric::listColumn;
constexpr int kMinListWidth = metric::listColumn / 2;  // narrower than this, the list goes
constexpr int kMinCanvasWidth = 320;                    // the toolbar and a frame's width
constexpr int kHeader = 28;              // a frame's title row
constexpr int kEdge = 8;                 // how near an edge a press resizes
constexpr int kTopEdge = 4;              // the top's band is thin: the header under it moves
constexpr int kHandle = 6;               // the link handle's radius
constexpr int kCanvasMargin = 240;       // room past the last object to drop more
constexpr int kDragThreshold = 4;
constexpr int kScoreScale = 2;           // a scoreboard's number, twice a title
constexpr int kSheetWidth = 720;
constexpr int kSqlHeight = 140;
constexpr int kCodeFieldInset = 2;       // the editor inside its frame, clear of the rounded corners
constexpr int kMaxTableRows = 1000;      // a data table shows a page, as the grid does
const QString kWorkspace = QStringLiteral("workspace");

QString tr(const char* text) { return QCoreApplication::translate("MetricsBoard", text); }

// What a session is opened with: everything but how the connection is shown, sorted
// and asked about, which a running session reads from the board instead.
QJsonObject sessionPart(const rowan::ConnectionProfile& profile) {
    QJsonObject json = rowan::profileToJson(profile);
    for (const char* key : {"name", "lastUsed", "safeMode", "color", "label", "group"}) json.remove(QLatin1String(key));
    return json;
}

bool sameSession(const rowan::ConnectParams& a, const rowan::ConnectParams& b) {
    return sessionPart(a.profile) == sessionPart(b.profile) && a.password == b.password &&
           a.sslKeyPassword == b.sslKeyPassword && a.sshSecret == b.sshSecret;
}

// A one-line label that ends in an ellipsis when its frame is too narrow, instead of
// being cut at both ends; text() keeps the whole value and the tooltip shows it.
class ElidedLabel : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QRect area = contentsRect();
        const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight, area.width());
        setToolTip(shown == text() ? QString() : text());
        style()->drawItemText(&p, area, int(alignment()), palette(), isEnabled(), shown, foregroundRole());
    }
};

QString icon(m::Kind kind) {
    switch (kind) {
    case m::Kind::Table: return QStringLiteral("table");
    case m::Kind::Score: return QStringLiteral("gauge");
    case m::Kind::Bar: return QStringLiteral("chart-column");
    case m::Kind::Line: return QStringLiteral("chart-line");
    case m::Kind::Pie: return QStringLiteral("chart-pie");
    case m::Kind::Exporter: return QStringLiteral("download");
    case m::Kind::Importer: return QStringLiteral("upload");
    case m::Kind::Input: return QStringLiteral("text-cursor-input");
    case m::Kind::Dropdown: return QStringLiteral("list");
    case m::Kind::Button: return QStringLiteral("mouse-pointer-click");
    case m::Kind::Connection: return QStringLiteral("plug");
    }
    return QStringLiteral("layout-dashboard");
}

rowan::chart::Spec specFor(const m::Object& o) {
    rowan::chart::Spec spec;
    spec.style = o.kind == m::Kind::Line ? rowan::chart::Style::Line : o.kind == m::Kind::Pie ? rowan::chart::Style::Pie : rowan::chart::Style::Bar;
    spec.x = o.x;
    spec.y = o.y;
    return spec;
}

bool linkable(m::Kind kind) { return m::isControl(kind) || kind == m::Kind::Connection; }

}  // namespace

// --- The store -----------------------------------------------------------------

BoardStore& BoardStore::instance() {
    static BoardStore* store = new BoardStore;
    return *store;
}

QString BoardStore::path() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("metrics-boards.json"));
}

BoardStore::BoardStore() : save_(new QTimer(this)) {
    save_->setSingleShot(true);
    save_->setInterval(kSaveDelayMs);
    connect(save_, &QTimer::timeout, this, &BoardStore::saveNow);
    reload();
}

void BoardStore::reload() {
    QFile f(path());
    boards_ = f.open(QIODevice::ReadOnly) ? m::boardsFromJson(QJsonDocument::fromJson(f.readAll()).object()) : QList<m::Board>{};
}

m::Board* BoardStore::find(const QString& id) {
    for (m::Board& b : boards_)
        if (b.id == id) return &b;
    return nullptr;
}

void BoardStore::changed() { save_->start(); }

void BoardStore::saveNow() {
    save_->stop();
    QDir().mkpath(QFileInfo(path()).absolutePath());
    QSaveFile f(path());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(m::toJson(boards_)).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

// --- A frame ---------------------------------------------------------------------

// Transparent and above the content, masked to the header, the edges and the link
// handle, so those show their cursor and start a drag even with the content under them.
class FrameGrips : public QWidget {
public:
    explicit FrameGrips(ObjectFrame* frame) : QWidget(frame), frame_(frame) {
        setObjectName(QStringLiteral("MetricsGrips"));
        setMouseTracking(true);
        setAttribute(Qt::WA_NoSystemBackground);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return event->ignore();
        frame_->mousePressEvent(event);
        setCursor(ObjectFrame::cursorFor(frame_->drag_, frame_->edges_, true));
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        frame_->mouseMoveEvent(event);
        if (!(event->buttons() & Qt::LeftButton)) hover(event->position().toPoint());
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return event->ignore();
        const QPoint global = event->globalPosition().toPoint();
        QPointer<FrameGrips> alive(this);
        frame_->mouseReleaseEvent(event);
        // The frame may have snapped to the grid; the cursor is for where the pointer is now.
        if (alive) hover(mapFromGlobal(global));
    }

private:
    void hover(const QPoint& pos) { setCursor(ObjectFrame::cursorFor(frame_->dragAt(pos), frame_->edgesAt(pos), false)); }
    ObjectFrame* frame_;
};

ObjectFrame::ObjectFrame(const QString& id, MetricsBoard* board, QWidget* parent) : QWidget(parent), id_(id), board_(board) {
    setObjectName(QStringLiteral("MetricsObject"));
    setMouseTracking(true);
    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::UiMedium));
    title_->setAttribute(Qt::WA_TransparentForMouseEvents);
    status_ = new QLabel(this);
    status_->setProperty("role", "secondary");
    status_->setFont(uikit::font(FontRole::Status));
    status_->setAttribute(Qt::WA_TransparentForMouseEvents);
    refresh_ = new uikit::IconButton(QStringLiteral("refresh-cw"), tr("Refresh"), this);
    refresh_->setCompact(metric::rowSidebar - metric::s4, metric::iconSmall);
    refresh_->setProperty("noShortcut", true);
    connect(refresh_, &uikit::IconButton::clicked, this, [this] { board_->refresh(id_); });
    auto* head = new QHBoxLayout;
    // Room on the left for the kind's icon, painted there.
    head->setContentsMargins(metric::s8 + metric::iconSmall + metric::s4, 0, metric::s4, 0);
    head->setSpacing(metric::s8);
    head->addWidget(title_, 1);
    head->addWidget(status_);
    head->addWidget(refresh_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* headBox = new QWidget(this);
    headBox->setFixedHeight(kHeader);
    headBox->setLayout(head);
    headBox->setAttribute(Qt::WA_TransparentForMouseEvents, false);
    headBox->setMouseTracking(true);
    layout->addWidget(headBox);
    grips_ = new FrameGrips(this);
    refresh_->installEventFilter(this);
    rebuild();
}

QWidget* ObjectFrame::grips() const { return grips_; }

// The grips take the mouse only where a press moves, resizes or links; the
// refresh button stays the button's.
void ObjectFrame::updateGrips() {
    grips_->setGeometry(rect());
    const m::Object* o = object();
    const m::Board* b = board_->board();
    QRegion zones;
    if (o && b && !b->locked) {
        zones += QRect(0, 0, width(), kHeader);
        zones += QRect(0, 0, kEdge, height());
        zones += QRect(width() - kEdge, 0, kEdge, height());
        zones += QRect(0, height() - kEdge, width(), kEdge);
        if (refresh_->isVisibleTo(this)) zones -= QRect(refresh_->mapTo(this, QPoint()), refresh_->size());
    }
    if (o && linkable(o->kind)) {
        const int r = kHandle + 3;  // as dragAt reaches
        zones += QRegion(QRect(handle() - QPoint(r, r), QSize(2 * r + 1, 2 * r + 1)), QRegion::Ellipse);
    }
    // An empty mask would mean the whole frame.
    grips_->setMask(zones);
    grips_->setVisible(!zones.isEmpty());
    grips_->raise();
}

void ObjectFrame::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateGrips();
}

bool ObjectFrame::eventFilter(QObject* watched, QEvent* event) {
    if (watched == refresh_) {
        const QEvent::Type t = event->type();
        if (t == QEvent::Move || t == QEvent::Resize || t == QEvent::Show || t == QEvent::Hide) updateGrips();
    }
    return QWidget::eventFilter(watched, event);
}

Qt::CursorShape ObjectFrame::cursorFor(Drag drag, Qt::Edges edges, bool pressed) {
    switch (drag) {
    case Drag::Move: return pressed ? Qt::ClosedHandCursor : Qt::OpenHandCursor;
    case Drag::Link: return Qt::CrossCursor;
    case Drag::Resize:
        if (edges == (Qt::TopEdge | Qt::LeftEdge) || edges == (Qt::BottomEdge | Qt::RightEdge)) return Qt::SizeFDiagCursor;
        if (edges == (Qt::TopEdge | Qt::RightEdge) || edges == (Qt::BottomEdge | Qt::LeftEdge)) return Qt::SizeBDiagCursor;
        return (edges & (Qt::LeftEdge | Qt::RightEdge)) ? Qt::SizeHorCursor : Qt::SizeVerCursor;
    case Drag::None: break;
    }
    return Qt::ArrowCursor;
}

const m::Object* ObjectFrame::object() const {
    const m::Board* b = board_->board();
    return b ? b->find(id_) : nullptr;
}

// What it shows, made for its kind.
void ObjectFrame::rebuild() {
    const m::Object* o = object();
    if (!o) return;
    setMinimumSize(m::leastSizeFor(o->kind));  // a resize stops here, so it never shrinks out of sight
    setGeometry(o->rect);
    title_->setText(o->label);
    title_->setToolTip(o->label);
    refresh_->setVisible(m::showsData(o->kind) || (o->kind == m::Kind::Dropdown && !o->sql.isEmpty()));
    if (body_) body_->deleteLater();
    body_ = new QWidget(this);
    table_ = nullptr;
    chart_ = nullptr;
    score_ = detail_ = nullptr;
    input_ = nullptr;
    dropdown_ = nullptr;
    button_ = nullptr;
    // The message lives in the body, so it's made again with it.
    const QString kept = message_ ? message_->text() : QString();
    message_ = new QLabel(kept, body_);
    message_->setWordWrap(true);
    message_->setAlignment(Qt::AlignCenter);
    message_->setProperty("role", "secondary");
    auto* inner = new QVBoxLayout(body_);
    inner->setContentsMargins(metric::s8, metric::s4, metric::s8, metric::s8);
    switch (o->kind) {
    case m::Kind::Table:
        table_ = new QTableWidget(body_);
        uikit::followItemTokens(table_->model());
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->verticalHeader()->hide();
        // Drawn like the other grids: their header, rows, striping and no cell lines.
        table_->setHorizontalHeader(new uikit::GridHeader(table_));
        table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        table_->horizontalHeader()->setHighlightSections(false);
        table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        table_->setItemDelegate(new GridDelegate(table_));
        table_->setShowGrid(false);
        table_->setWordWrap(false);
        table_->setFrameShape(QFrame::NoFrame);
        table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        uikit::styleGrid(table_);
        GridDelegate::installRowTab(table_);
        inner->addWidget(table_);
        break;
    case m::Kind::Score:
        score_ = new ElidedLabel(QStringLiteral("–"), body_);
        {
            QFont f = uikit::font(FontRole::Title);
            f.setPointSizeF(f.pointSizeF() * kScoreScale);
            score_->setFont(f);
        }
        score_->setAlignment(Qt::AlignCenter);
        detail_ = new ElidedLabel(body_);
        detail_->setAlignment(Qt::AlignCenter);
        detail_->setProperty("role", "secondary");
        inner->addStretch();
        inner->addWidget(score_);
        inner->addWidget(detail_);
        inner->addStretch();
        break;
    case m::Kind::Bar:
    case m::Kind::Line:
    case m::Kind::Pie:
        chart_ = new ChartCanvas(body_);
        chart_->setSpec(specFor(*o));
        inner->addWidget(chart_);
        break;
    case m::Kind::Input:
        input_ = new QLineEdit(o->value, body_);
        input_->setPlaceholderText(QStringLiteral("$") + o->name);
        inner->addWidget(input_);
        connect(input_, &QLineEdit::textEdited, this, [this](const QString& text) {
            if (m::Board* b = board_->board())
                if (m::Object* obj = b->find(id_)) obj->value = text;
            BoardStore::instance().changed();
        });
        connect(input_, &QLineEdit::returnPressed, this, [this] {
            const m::Object* obj = object();
            if (obj && obj->submit == m::Submit::Enter) board_->submit(id_);
        });
        connect(input_, &QLineEdit::editingFinished, this, [this] {
            const m::Object* obj = object();
            if (obj && obj->submit == m::Submit::EndEditing) board_->submit(id_);
        });
        break;
    case m::Kind::Dropdown:
        dropdown_ = new QComboBox(body_);
        dropdown_->addItems(o->choices);
        dropdown_->setCurrentText(o->value);
        inner->addWidget(dropdown_);
        connect(dropdown_, &QComboBox::activated, this, [this] {
            if (m::Board* b = board_->board())
                if (m::Object* obj = b->find(id_)) obj->value = dropdown_->currentText();
            BoardStore::instance().changed();
            const m::Object* obj = object();
            if (obj && obj->submit == m::Submit::Change) board_->submit(id_);
        });
        break;
    case m::Kind::Button:
    case m::Kind::Exporter:
    case m::Kind::Importer:
        button_ = new QPushButton(o->kind == m::Kind::Button ? o->label
                                  : o->kind == m::Kind::Exporter ? tr("Export…")
                                                                 : tr("Import…"),
                                  body_);
        button_->setObjectName(QStringLiteral("MetricsButton"));
        inner->addWidget(button_);
        connect(button_, &QPushButton::clicked, this, [this] { board_->submit(id_); });
        break;
    case m::Kind::Connection: {
        QString text = tr("This connection");
        for (const rowan::ConnectionProfile& p : rowan::ProfileStore().load())
            if (p.id == o->profileId) text = p.name;
        if (!o->database.isEmpty()) text += QStringLiteral(" · ") + o->database;
        auto* label = new QLabel(text, body_);
        label->setAlignment(Qt::AlignCenter);
        inner->addWidget(label);
        break;
    }
    }
    if (o->kind == m::Kind::Button) title_->setText(QString());
    inner->addWidget(message_);
    message_->setVisible(!message_->text().isEmpty());
    if (chart_) chart_->setVisible(message_->text().isEmpty());
    static_cast<QVBoxLayout*>(layout())->addWidget(body_, 1);
    // A data object with nothing to run says how to start.
    if (m::showsData(o->kind) && o->sql.trimmed().isEmpty()) showMessage(tr("Click the title to add its query."));
    updateGrips();
    update();
}

void ObjectFrame::showResult(const rowan::QueryResult& r) {
    const m::Object* o = object();
    if (!o) return;
    if (!r.error.isEmpty()) {
        showMessage(r.error.section(u'\n', 0, 0), true);
        return;
    }
    message_->clear();
    message_->hide();
    if (table_) table_->show();
    if (chart_) chart_->show();
    status_->setText(QLocale().toString(QTime::currentTime(), QLocale::ShortFormat));
    const auto indexOf = [&](const QString& name) {
        for (int i = 0; i < r.columns.size(); ++i)
            if (r.columns[i].name == name) return i;
        return -1;
    };
    switch (o->kind) {
    case m::Kind::Table: {
        table_->clear();
        table_->setColumnCount(int(r.columns.size()));
        QStringList names;
        for (const rowan::ColumnInfo& c : r.columns) names.append(c.name);
        table_->setHorizontalHeaderLabels(names);
        const int rows = int(std::min<qsizetype>(r.rows.size(), kMaxTableRows));
        table_->setRowCount(rows);
        for (int i = 0; i < rows; ++i)
            for (int c = 0; c < r.columns.size(); ++c) {
                const QString v = r.rows[i].value(c);
                auto* item = new QTableWidgetItem(v.isNull() ? QStringLiteral("NULL") : v);
                if (v.isNull()) {
                    item->setForeground(uikit::color(Token::TextTertiary));
                    item->setData(uikit::ItemTokenRole, int(Token::TextTertiary));
                }
                // Both centered in the row, so text and numbers share a baseline; unset, text sat at the top.
                item->setTextAlignment((r.columns[c].numeric ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
                table_->setItem(i, c, item);
            }
        break;
    }
    case m::Kind::Score: {
        const int s = o->score.isEmpty() ? 0 : indexOf(o->score);
        const int d = o->detail.isEmpty() ? (r.columns.size() > 1 ? 1 : -1) : indexOf(o->detail);
        const rowan::Row first = r.rows.value(0);
        score_->setText(r.rows.isEmpty() || s < 0 ? QStringLiteral("–") : first.value(s).isNull() ? QStringLiteral("NULL") : first.value(s));
        detail_->setText(d >= 0 ? first.value(d) : QString());
        if (s < 0) showMessage(tr("No column named %1.").arg(o->score), true);
        break;
    }
    case m::Kind::Bar:
    case m::Kind::Line:
    case m::Kind::Pie: {
        rowan::chart::Spec spec = specFor(*o);
        // No mapping yet: the chart guesses, as the Chart tab does.
        if (spec.x.isEmpty() || spec.y.isEmpty()) {
            const rowan::chart::Spec guess = rowan::chart::guess(r.columns);
            if (spec.x.isEmpty()) spec.x = guess.x;
            if (spec.y.isEmpty()) spec.y = guess.y;
        }
        chart_->setData(r.columns, r.rows);
        chart_->setSpec(spec);
        if (!chart_->message().isEmpty()) showMessage(chart_->message());
        break;
    }
    case m::Kind::Dropdown: {
        const QString keep = dropdown_->currentText();
        dropdown_->clear();
        for (const rowan::Row& row : r.rows) dropdown_->addItem(row.value(0));
        dropdown_->setCurrentText(!o->value.isEmpty() ? o->value : keep);
        break;
    }
    default: break;
    }
}

void ObjectFrame::showMessage(const QString& text, bool error) {
    message_->setText(text);
    message_->setProperty("role", error ? "danger" : "secondary");
    message_->style()->unpolish(message_);
    message_->style()->polish(message_);
    message_->setVisible(!text.isEmpty());
    // An error takes the room the result would have had. A chart with anything to say
    // has nothing to draw, so the message is its only empty state.
    if (table_) table_->setVisible(!error);
    if (chart_) chart_->setVisible(text.isEmpty());
}

void ObjectFrame::setBusy(bool busy) {
    if (busy) status_->setText(tr("Loading…"));
    refresh_->setEnabled(!busy);
}

QPoint ObjectFrame::handle() const { return {width() - kHandle - 2, height() / 2}; }

ObjectFrame::Drag ObjectFrame::dragAt(const QPoint& pos) const {
    const m::Object* o = object();
    if (!o) return Drag::None;
    if (linkable(o->kind) && QLineF(pos, handle()).length() <= kHandle + 3) return Drag::Link;
    const m::Board* b = board_->board();
    if (b && b->locked) return Drag::None;
    if (edgesAt(pos)) return Drag::Resize;
    if (pos.y() < kHeader) return Drag::Move;
    return Drag::None;
}

// Every edge and corner resizes.
Qt::Edges ObjectFrame::edgesAt(const QPoint& pos) const {
    Qt::Edges edges;
    if (pos.x() < kEdge) edges |= Qt::LeftEdge;
    if (pos.x() >= width() - kEdge) edges |= Qt::RightEdge;
    if (pos.y() < kTopEdge) edges |= Qt::TopEdge;
    if (pos.y() >= height() - kEdge) edges |= Qt::BottomEdge;
    return edges;
}

void ObjectFrame::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
    p.setBrush(uikit::color(Token::BgElevated));
    p.drawRoundedRect(r, metric::radiusPopover, metric::radiusPopover);
    // Filled, not stroked, so the rule lands on one row of pixels.
    p.fillRect(QRect(1, kHeader, width() - 2, metric::hairline), uikit::color(Token::Separator));
    const m::Object* o = object();
    if (!o) return;
    p.drawPixmap(QPointF(metric::s8, (kHeader - metric::iconSmall) / 2.0),
                 uikit::icons::pixmap(icon(o->kind), metric::iconSmall, uikit::color(Token::TextSecondary), devicePixelRatioF()));
    // The link handle, for controls and connections.
    if (linkable(o->kind)) {
        p.setPen(QPen(uikit::color(Token::Accent), 1.5));
        p.setBrush(uikit::color(Token::BgElevated));
        p.drawEllipse(QPointF(handle()), kHandle, kHandle);
    }
    // The resize corner.
    const m::Board* b = board_->board();
    if (b && !b->locked) {
        p.setPen(QPen(uikit::color(Token::TextTertiary), 1));
        for (int i = 3; i <= 9; i += 3) p.drawLine(QPointF(width() - i, height() - 2), QPointF(width() - 2, height() - i));
    }
}

void ObjectFrame::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    drag_ = dragAt(event->position().toPoint());
    edges_ = drag_ == Drag::Resize ? edgesAt(event->position().toPoint()) : Qt::Edges();
    pressAt_ = event->globalPosition().toPoint();
    startRect_ = geometry();
    moved_ = false;
    raise();
    if (drag_ == Drag::Link) board_->startLink(id_, mapToParent(handle()));
    if (drag_ == Drag::None && event->position().y() < kHeader) drag_ = Drag::None;
}

// The grips show the cursor; the frame itself keeps the arrow.
void ObjectFrame::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton)) return;
    const QPoint delta = event->globalPosition().toPoint() - pressAt_;
    if (delta.manhattanLength() > kDragThreshold) moved_ = true;
    if (!moved_) return;
    if (drag_ == Drag::Move) move(startRect_.topLeft() + delta);
    else if (drag_ == Drag::Resize) {
        // The far side stays where it is; none goes under the minimum.
        QRect r = startRect_;
        const QSize least = minimumSize().expandedTo(QSize(1, 1));
        if (edges_ & Qt::LeftEdge) r.setLeft(qMin(startRect_.left() + delta.x(), startRect_.right() - least.width() + 1));
        if (edges_ & Qt::RightEdge) r.setRight(qMax(startRect_.right() + delta.x(), startRect_.left() + least.width() - 1));
        if (edges_ & Qt::TopEdge) r.setTop(qMin(startRect_.top() + delta.y(), startRect_.bottom() - least.height() + 1));
        if (edges_ & Qt::BottomEdge) r.setBottom(qMax(startRect_.bottom() + delta.y(), startRect_.top() + least.height() - 1));
        setGeometry(r);
    }
    else if (drag_ == Drag::Link) board_->moveLink(mapToParent(event->position().toPoint()));
    if (drag_ != Drag::None) parentWidget()->update();
}

void ObjectFrame::mouseReleaseEvent(QMouseEvent* event) {
    const Drag was = std::exchange(drag_, Drag::None);
    if (was == Drag::Link) {
        board_->finishLink(mapToParent(event->position().toPoint()));
        return;
    }
    if (moved_ && (was == Drag::Move || was == Drag::Resize)) {
        if (m::Board* b = board_->board())
            if (m::Object* o = b->find(id_)) {
                o->rect = m::snapped(geometry(), o->kind);
                setGeometry(o->rect);
            }
        board_->objectMoved(id_);
        return;
    }
    // A click on the title opens its settings, like a click on the object.
    if (!moved_ && event->position().y() < kHeader && event->button() == Qt::LeftButton) board_->edit(id_);
}

void ObjectFrame::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    menu.addAction(tr("Settings…"), this, [this] { board_->edit(id_); });
    const m::Object* o = object();
    if (o && m::showsData(o->kind)) menu.addAction(tr("Refresh"), this, [this] { board_->refresh(id_); });
    menu.addAction(tr("Remove Links"), this, [this] { board_->unlink(id_); });
    menu.addSeparator();
    // Delete runs once the menu has closed: the menu belongs to this frame, which it removes.
    QAction* remove = menu.addAction(tr("Delete"));
    if (menu.exec(event->globalPos()) == remove) board_->askRemove(id_);
}

// --- The canvas ----------------------------------------------------------------------

BoardCanvas::BoardCanvas(MetricsBoard* board, QWidget* parent) : QWidget(parent), board_(board) {
    setObjectName(QStringLiteral("MetricsCanvas"));
    setContextMenuPolicy(Qt::DefaultContextMenu);
}

void BoardCanvas::setLinking(const QPoint& from, const QPoint& to) {
    linkFrom_ = from;
    linkTo_ = to;
    update();
}

QSize BoardCanvas::sizeHint() const {
    QRect all;
    if (const m::Board* b = board_->board())
        for (const m::Object& o : b->objects) all = all.united(o.rect);
    return {all.right() + kCanvasMargin, all.bottom() + kCanvasMargin};
}

void BoardCanvas::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    p.fillRect(event->rect(), uikit::color(Token::BgWindow));
    const m::Board* b = board_->board();
    if (!b) return;
    // Grid: dots on the snap grid, and the links between objects.
    if (b->grid) {
        p.setPen(QPen(uikit::color(Token::Separator), 1.5));
        const QRect r = event->rect();
        const int step = m::kGrid * 3;
        for (int x = r.left() - r.left() % step; x <= r.right(); x += step)
            for (int y = r.top() - r.top() % step; y <= r.bottom(); y += step) p.drawPoint(x, y);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(uikit::color(Token::Accent), 1.5, Qt::DashLine));
        for (const m::Link& l : b->links) {
            const ObjectFrame* from = board_->frame(l.from);
            const ObjectFrame* to = board_->frame(l.to);
            if (!from || !to) continue;
            const QPointF a = from->mapToParent(from->handle());
            const QRect target = to->geometry();
            QPainterPath path(a);
            QPointF z;
            constexpr qreal kClear = 24;  // how far right of the handle a target must start to be met from the side
            if (target.left() > a.x() + kClear) {
                // To its right: into its left side.
                z = QPointF(target.left(), target.center().y());
                const qreal bend = std::max<qreal>(40, (z.x() - a.x()) / 2);
                path.cubicTo(a + QPointF(bend, 0), z - QPointF(bend, 0), z);
            } else {
                // Below or above: out to the right a little, then into its top or bottom.
                const bool below = target.top() > a.y();
                z = QPointF(target.center().x(), below ? target.top() : target.bottom());
                const qreal reach = std::max<qreal>(40, std::abs(z.y() - a.y()) / 2);
                path.cubicTo(a + QPointF(kClear * 2, 0), z + QPointF(0, below ? -reach : reach), z);
            }
            p.drawPath(path);
            p.setBrush(uikit::color(Token::Accent));
            p.drawEllipse(z, 3, 3);
            p.setBrush(Qt::NoBrush);
        }
    }
    if (!linkFrom_.isNull()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(uikit::color(Token::Accent), 2));
        p.drawLine(linkFrom_, linkTo_);
    }
}

void BoardCanvas::contextMenuEvent(QContextMenuEvent* event) {
    const m::Board* b = board_->board();
    if (!b) return;
    QMenu menu(this);
    QMenu* add = menu.addMenu(tr("Add"));
    const QPoint at = event->pos();
    for (int k = int(m::Kind::Table); k <= int(m::Kind::Connection); ++k) {
        const m::Kind kind = m::Kind(k);
        add->addAction(uikit::icons::icon(icon(kind), uikit::color(Token::TextSecondary)), m::kindName(kind), this,
                       [this, kind, at] { board_->addObject(kind, at); });
        if (kind == m::Kind::Pie || kind == m::Kind::Importer || kind == m::Kind::Button) add->addSeparator();
    }
    menu.exec(event->globalPos());
}

// --- The board -------------------------------------------------------------------------

std::function<QString(const QString&, const QString&)>& MetricsBoard::exportChooser() {
    static std::function<QString(const QString&, const QString&)> chooser = [](const QString& suggested, const QString& format) {
        const QString filter = format == u"json"    ? QObject::tr("JSON (*.json)")
                               : format == u"sql"   ? QObject::tr("SQL (*.sql)")
                               : format == u"excel" ? QObject::tr("Excel workbook (*.xlsx)")
                                                    : QObject::tr("CSV (*.csv)");
        return QFileDialog::getSaveFileName(QApplication::activeWindow(), QObject::tr("Export"), suggested, filter);
    };
    return chooser;
}

MetricsBoard::MetricsBoard(uikit::FramelessWindow* host, Session::DriverFactory factory, QWidget* parent)
    : QWidget(parent), host_(host), factory_(std::move(factory)), clock_(new QTimer(this)) {
    setObjectName(QStringLiteral("MetricsBoard"));
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("MetricsBoards"));
    list_->setProperty("pane", true);
    list_->setFixedWidth(kListWidth);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const auto button = [this](const QString& name, const QString& tip, const char* object) {
        auto* b = new uikit::IconButton(name, tip, this);
        b->setObjectName(QLatin1String(object));
        b->setProperty("noShortcut", true);
        return b;
    };
    status_ = button(QStringLiteral("pause"), tr("Pause Refreshing"), "MetricsStatus");
    add_ = button(QStringLiteral("plus"), tr("Add"), "MetricsAdd");
    lock_ = button(QStringLiteral("lock-open"), tr("Lock"), "MetricsLock");
    grid_ = button(QStringLiteral("grid-3x3"), tr("Grid"), "MetricsGrid");
    // Both toggles show on the same way: checked, in the accent.
    lock_->setCheckable(true);
    grid_->setCheckable(true);
    back_ = button(QStringLiteral("database"), tr("Database"), "MetricsBack");
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(metric::s8, metric::s4, metric::s8, metric::s4);
    bar->setSpacing(metric::s4);
    bar->addWidget(status_);
    bar->addWidget(add_);
    bar->addWidget(lock_);
    bar->addWidget(grid_);
    bar->addStretch();
    bar->addWidget(back_);
    canvas_ = new BoardCanvas(this, nullptr);
    scroll_ = new QScrollArea(this);
    scroll_->setWidget(canvas_);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    empty_ = new QLabel(tr("Add a board from the list's menu to start."), this);
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setProperty("role", "secondary");
    auto* right = new QVBoxLayout;
    right->setContentsMargins(0, 0, 0, 0);
    right->setSpacing(0);
    right->addLayout(bar);
    right->addWidget(scroll_, 1);
    right->addWidget(empty_, 1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(metric::s8, metric::s8, 0, 0);
    layout->setSpacing(metric::s8);
    layout->addWidget(list_);
    layout->addLayout(right, 1);

    confirm_ = new ConfirmSheet(host);
    settings_ = new uikit::SlidePanel(uikit::SlidePanel::Mode::Sheet, host);
    settings_->setObjectName(QStringLiteral("MetricsSettings"));
    settings_->setSheetWidth(kSheetWidth);

    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < list_->count()) showBoard(list_->item(row)->data(Qt::UserRole).toString());
    });
    connect(list_, &QListWidget::customContextMenuRequested, this, &MetricsBoard::showListMenu);
    connect(status_, &uikit::IconButton::clicked, this, [this] { setRunning(!running_); });
    connect(add_, &uikit::IconButton::clicked, this, &MetricsBoard::showAddMenu);
    connect(lock_, &uikit::IconButton::clicked, this, [this] {
        if (m::Board* b = board()) setLocked(!b->locked);
    });
    connect(grid_, &uikit::IconButton::clicked, this, [this] {
        if (m::Board* b = board()) setGrid(!b->grid);
    });
    connect(back_, &uikit::IconButton::clicked, this, &MetricsBoard::backRequested);
    clock_->setInterval(kTickMs);
    connect(clock_, &QTimer::timeout, this, &MetricsBoard::tick);
    fillList();
}

MetricsBoard::~MetricsBoard() { BoardStore::instance().saveNow(); }

void MetricsBoard::setConnection(const rowan::ConnectParams& params) {
    const bool reopen = !sameSession(params_, params);
    params_ = params;
    passwords_.insert(kWorkspace, params.password);
    if (reopen) dropSession(kWorkspace);
}

void MetricsBoard::dropSession(const QString& key) {
    opened_.remove(key);
    Session* session = sessions_.take(key);
    for (auto it = runKeys_.begin(); it != runKeys_.end();) {
        if (it.value() != key) {
            ++it;
            continue;
        }
        const QString id = runs_.take(it.key());
        loading_.remove(id);
        if (ObjectFrame* f = frames_.value(id)) f->setBusy(false);
        it = runKeys_.erase(it);
    }
    if (!session) return;
    session->disconnect(this);
    session->deleteLater();  // a run still going is cancelled with it
}

m::Board* MetricsBoard::board() { return BoardStore::instance().find(boardId_); }

void MetricsBoard::save() { BoardStore::instance().changed(); }

void MetricsBoard::fillList() {
    const QSignalBlocker block(list_);
    list_->clear();
    for (const m::Board& b : BoardStore::instance().boards()) {
        auto* item = new QListWidgetItem(uikit::icons::icon(QStringLiteral("layout-dashboard"), uikit::color(Token::TextSecondary)), b.name, list_);
        item->setData(Qt::UserRole, b.id);
        if (b.id == boardId_) list_->setCurrentItem(item);
    }
}

void MetricsBoard::showBoard(const QString& id) {
    if (!BoardStore::instance().find(id)) return;
    boardId_ = id;
    loading_.clear();
    runs_.clear();
    runKeys_.clear();
    lastRun_.clear();
    errors_.clear();
    fillList();
    rebuildCanvas();
    // A board opens at its top left, whatever the last one was scrolled to.
    scroll_->horizontalScrollBar()->setValue(0);
    scroll_->verticalScrollBar()->setValue(0);
    // A board opens with its data loaded, then refreshes on its own schedule.
    if (m::Board* b = board())
        for (const m::Object& o : b->objects)
            if (m::showsData(o.kind) || (o.kind == m::Kind::Dropdown && !o.sql.isEmpty())) refresh(o.id, false);
}

void MetricsBoard::rebuildCanvas() {
    qDeleteAll(frames_);
    frames_.clear();
    m::Board* b = board();
    scroll_->setVisible(b != nullptr);
    empty_->setVisible(b == nullptr);
    for (QWidget* w : {static_cast<QWidget*>(status_), static_cast<QWidget*>(add_), static_cast<QWidget*>(lock_), static_cast<QWidget*>(grid_)})
        w->setEnabled(b != nullptr);
    if (!b) return;
    for (const m::Object& o : b->objects) {
        auto* f = new ObjectFrame(o.id, this, canvas_);
        frames_.insert(o.id, f);
        f->show();
    }
    showToggles();
    canvas_->setMinimumSize(canvas_->sizeHint());
    canvas_->update();
}

QString MetricsBoard::newBoard(const QString& name) {
    m::Board b;
    b.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString base = name.isEmpty() ? tr("Board") : name;
    b.name = base;
    for (int n = 2; std::any_of(BoardStore::instance().boards().begin(), BoardStore::instance().boards().end(),
                                [&](const m::Board& o) { return o.name == b.name; });
         ++n)
        b.name = QStringLiteral("%1 %2").arg(base).arg(n);
    BoardStore::instance().boards().append(b);
    save();
    showBoard(b.id);
    return b.id;
}

void MetricsBoard::renameBoard(const QString& id, const QString& name) {
    if (m::Board* b = BoardStore::instance().find(id); b && !name.trimmed().isEmpty()) {
        b->name = name.trimmed();
        save();
        fillList();
    }
}

QString MetricsBoard::duplicateBoard(const QString& id) {
    const m::Board* from = BoardStore::instance().find(id);
    if (!from) return {};
    // A copy through the file format, so every object and link gets new ids.
    QJsonObject json = m::toJson(*from);
    QByteArray text = QJsonDocument(json).toJson();
    for (const m::Object& o : from->objects) text.replace(o.id.toUtf8(), QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8());
    m::Board copy = m::fromJson(QJsonDocument::fromJson(text).object());
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    copy.name = tr("%1 copy").arg(from->name);
    BoardStore::instance().boards().append(copy);
    save();
    showBoard(copy.id);
    return copy.id;
}

void MetricsBoard::deleteBoard(const QString& id) {
    QList<m::Board>& boards = BoardStore::instance().boards();
    boards.erase(std::remove_if(boards.begin(), boards.end(), [&](const m::Board& b) { return b.id == id; }), boards.end());
    save();
    if (boardId_ == id) {
        boardId_ = boards.isEmpty() ? QString() : boards.first().id;
        if (boardId_.isEmpty()) {
            fillList();
            rebuildCanvas();
        } else {
            showBoard(boardId_);
        }
    } else {
        fillList();
    }
}

// As an object's Delete: asked first, Delete in the danger style.
void MetricsBoard::askDeleteBoard(const QString& id) {
    const m::Board* b = BoardStore::instance().find(id);
    if (!b) return;
    const int count = int(b->objects.size());
    const QString text = count == 0 ? tr("It has nothing on it.")
                       : count == 1 ? tr("Its 1 object goes with it.")
                                    : tr("Its %1 objects go with it.").arg(count);
    confirm_->ask(tr("Delete %1?").arg(b->name), text, {tr("Cancel"), tr("Delete")}, [this, id](int choice) {
        if (choice == 1) deleteBoard(id);
    }, 1);
}

bool MetricsBoard::exportBoard(const QString& id, const QString& path, QString* error) {
    const m::Board* b = BoardStore::instance().find(id);
    if (!b) return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(m::toJson(*b)).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}

QString MetricsBoard::importBoard(const QString& path, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return {};
    }
    QJsonParseError parsed;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parsed);
    if (parsed.error != QJsonParseError::NoError || !doc.isObject() || !doc.object().contains(QLatin1String("objects"))) {
        if (error) *error = tr("%1 isn't a Metrics Board file.").arg(QFileInfo(path).fileName());
        return {};
    }
    m::Board b = m::fromJson(doc.object());
    // Imported twice, it's a second board, not the first one overwritten.
    if (BoardStore::instance().find(b.id)) b.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (b.name.isEmpty()) b.name = QFileInfo(path).completeBaseName();
    BoardStore::instance().boards().append(b);
    save();
    showBoard(b.id);
    return b.id;
}

void MetricsBoard::showListMenu(const QPoint& pos) {
    QMenu menu(this);
    QListWidgetItem* item = list_->itemAt(pos);
    const QString id = item ? item->data(Qt::UserRole).toString() : QString();
    menu.addAction(tr("New…"), this, [this] { newBoard(); });
    if (!id.isEmpty()) {
        menu.addAction(tr("Rename…"), this, [this, item, id] {
            // In place, as the sidebar's items rename.
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            list_->editItem(item);
            connect(list_->itemDelegate(), &QAbstractItemDelegate::closeEditor, this, [this, item, id] {
                renameBoard(id, item->text());
            }, Qt::SingleShotConnection);
        });
        menu.addAction(tr("Duplicate"), this, [this, id] { duplicateBoard(id); });
        menu.addAction(tr("Delete"), this, [this, id] { askDeleteBoard(id); });
    }
    menu.addSeparator();
    menu.addAction(tr("Import Metrics Board…"), this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Import Metrics Board"), {}, tr("Metrics Board (*.json)"));
        QString error;
        if (!path.isEmpty() && importBoard(path, &error).isEmpty() && !error.isEmpty()) empty_->setText(error);
    });
    if (!id.isEmpty())
        menu.addAction(tr("Export Metrics Board…"), this, [this, id] {
            const m::Board* b = BoardStore::instance().find(id);
            const QString path = QFileDialog::getSaveFileName(this, tr("Export Metrics Board"), b ? b->name + QStringLiteral(".json") : QString(),
                                                              tr("Metrics Board (*.json)"));
            if (!path.isEmpty()) exportBoard(id, path);
        });
    menu.exec(list_->viewport()->mapToGlobal(pos));
}

void MetricsBoard::showAddMenu() {
    if (!board()) return;
    QMenu menu(this);
    for (int k = int(m::Kind::Table); k <= int(m::Kind::Connection); ++k) {
        const m::Kind kind = m::Kind(k);
        menu.addAction(uikit::icons::icon(icon(kind), uikit::color(Token::TextSecondary)), m::kindName(kind), this, [this, kind] { addObject(kind); });
        if (kind == m::Kind::Pie || kind == m::Kind::Importer || kind == m::Kind::Button) menu.addSeparator();
    }
    menu.exec(add_->mapToGlobal(QPoint(0, add_->height())));
}

QString MetricsBoard::addObject(m::Kind kind, const QPoint& at) {
    m::Board* b = board();
    if (!b) return {};
    QPoint where = at;
    if (where.isNull()) {
        // Below everything already there.
        int bottom = 0;
        for (const m::Object& o : b->objects) bottom = std::max(bottom, o.rect.bottom());
        where = QPoint(m::kGrid * 2, b->objects.isEmpty() ? m::kGrid * 2 : bottom + m::kGrid * 2);
    }
    const m::Object o = m::make(kind, where, *b);
    b->objects.append(o);
    save();
    auto* f = new ObjectFrame(o.id, this, canvas_);
    frames_.insert(o.id, f);
    f->show();
    canvas_->setMinimumSize(canvas_->sizeHint());
    scroll_->ensureWidgetVisible(f);
    return o.id;
}

QString MetricsBoard::addChart(const QString& label, const QString& sql, m::Kind kind, const QString& x, const QStringList& y) {
    if (!board()) {
        if (BoardStore::instance().boards().isEmpty()) newBoard();
        else showBoard(BoardStore::instance().boards().first().id);
    }
    const QString id = addObject(kind);
    if (m::Object* o = board()->find(id)) {
        if (!label.isEmpty()) o->label = label;
        o->sql = sql;
        o->x = x;
        o->y = y;
    }
    objectChanged(id);
    refresh(id, false);
    return id;
}

void MetricsBoard::removeObject(const QString& id) {
    m::Board* b = board();
    if (!b) return;
    b->objects.erase(std::remove_if(b->objects.begin(), b->objects.end(), [&](const m::Object& o) { return o.id == id; }), b->objects.end());
    b->links.erase(std::remove_if(b->links.begin(), b->links.end(), [&](const m::Link& l) { return l.from == id || l.to == id; }), b->links.end());
    // Deleted later: the ask can come from inside the frame's own event handling.
    if (ObjectFrame* f = frames_.take(id)) {
        f->hide();
        f->deleteLater();
    }
    // Its settings go with it, from wherever it was deleted.
    if (editing_ == id) {
        editing_.clear();
        settings_->slideClosed();
    }
    save();
    canvas_->setMinimumSize(canvas_->sizeHint());
    canvas_->update();
}

// As other deletes in the app: asked first, Delete in the danger style.
void MetricsBoard::askRemove(const QString& id) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o) return;
    const QString text = b->sources(id).isEmpty() && b->targets(id).isEmpty() ? tr("It goes from this board.")
                                                                               : tr("It goes from this board, with its links.");
    confirm_->ask(tr("Delete %1?").arg(o->label), text, {tr("Cancel"), tr("Delete")}, [this, id](int choice) {
        if (choice == 1) removeObject(id);
    }, 1);
}

void MetricsBoard::link(const QString& from, const QString& to) {
    m::Board* b = board();
    const m::Object* source = b ? b->find(from) : nullptr;
    if (!source || !b->find(to) || from == to || !linkable(source->kind)) return;
    const m::Link l{from, to};
    if (b->links.contains(l)) return;
    b->links.append(l);
    save();
    canvas_->update();
}

void MetricsBoard::unlink(const QString& id) {
    m::Board* b = board();
    if (!b) return;
    b->links.erase(std::remove_if(b->links.begin(), b->links.end(), [&](const m::Link& l) { return l.from == id || l.to == id; }), b->links.end());
    save();
    canvas_->update();
}

void MetricsBoard::startLink(const QString& from, const QPoint& at) {
    linkFrom_ = from;
    canvas_->setLinking(at, at);
}

void MetricsBoard::moveLink(const QPoint& at) {
    if (ObjectFrame* f = frames_.value(linkFrom_)) canvas_->setLinking(f->mapToParent(f->handle()), at);
}

void MetricsBoard::finishLink(const QPoint& at) {
    canvas_->setLinking({}, {});
    const QString from = std::exchange(linkFrom_, QString());
    for (ObjectFrame* f : std::as_const(frames_))
        if (f->id() != from && f->geometry().contains(at)) link(from, f->id());
}

void MetricsBoard::objectChanged(const QString& id) {
    if (ObjectFrame* f = frames_.value(id)) f->rebuild();
    canvas_->setMinimumSize(canvas_->sizeHint());
    canvas_->update();
    save();
}

// Only its place changed, so its content and figures stay as they are.
void MetricsBoard::objectMoved(const QString&) {
    canvas_->setMinimumSize(canvas_->sizeHint());
    canvas_->update();
    save();
}

void MetricsBoard::setLocked(bool locked) {
    if (m::Board* b = board()) {
        b->locked = locked;
        showToggles();
        for (ObjectFrame* f : std::as_const(frames_)) {
            f->updateGrips();
            f->update();
        }
        save();
    }
}

void MetricsBoard::showToggles() {
    const m::Board* b = board();
    const bool locked = b && b->locked;
    lock_->setIcon(locked ? QStringLiteral("lock") : QStringLiteral("lock-open"), locked ? tr("Unlock") : tr("Lock"));
    lock_->setChecked(locked);
    grid_->setIcon(QStringLiteral("grid-3x3"), b && b->grid ? tr("Hide Grid") : tr("Show Grid"));
    grid_->setChecked(b && b->grid);
}

void MetricsBoard::setGrid(bool grid) {
    if (m::Board* b = board()) {
        b->grid = grid;
        showToggles();
        canvas_->update();
        save();
    }
}

void MetricsBoard::setRunning(bool on) {
    running_ = on;
    status_->setIcon(on ? QStringLiteral("pause") : QStringLiteral("play"), on ? tr("Pause Refreshing") : tr("Start Refreshing"));
}

// Only while it's on screen: a board in a hidden tab doesn't keep the server busy.
void MetricsBoard::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    fitList();
}

// The canvas and its toolbar keep their room; the list gives way, down to a narrow
// column, then goes until there's room again.
void MetricsBoard::fitList() {
    const int room = width() - kMinCanvasWidth - 2 * metric::s8;
    const bool fits = room >= kMinListWidth;
    if (fits) list_->setFixedWidth(std::min(room, kListWidth));
    list_->setVisible(fits);
}

void MetricsBoard::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    fitList();
    clock_->start();
    // Watching for the middle button over anything on the canvas, objects' tables
    // and inputs included, which would otherwise take it first.
    qApp->installEventFilter(this);
}

void MetricsBoard::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    clock_->stop();
    qApp->removeEventFilter(this);
    panning_ = false;
}

bool MetricsBoard::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
    if ((type == QEvent::FocusIn || type == QEvent::FocusOut) && watched->objectName() == u"MetricsSql")
        if (auto* box = qobject_cast<QWidget*>(watched->parent())) {
            box->setProperty("focused", type == QEvent::FocusIn);
            box->style()->unpolish(box);
            box->style()->polish(box);
        }
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseMove && type != QEvent::MouseButtonRelease) return QWidget::eventFilter(watched, event);
    auto* widget = qobject_cast<QWidget*>(watched);
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (type == QEvent::MouseButtonPress && mouse->button() == Qt::MiddleButton && widget &&
        (widget == scroll_->viewport() || widget == canvas_ || canvas_->isAncestorOf(widget))) {
        panning_ = true;
        panFrom_ = mouse->globalPosition().toPoint();
        canvas_->setCursor(Qt::ClosedHandCursor);
        return true;
    }
    if (!panning_) return QWidget::eventFilter(watched, event);
    if (type == QEvent::MouseMove) {
        const QPoint now = mouse->globalPosition().toPoint();
        const QPoint delta = now - panFrom_;
        panFrom_ = now;
        // Past the right or bottom edge the canvas grows, so there's always room to
        // pan into; the top left is where the board starts.
        QScrollBar* h = scroll_->horizontalScrollBar();
        QScrollBar* v = scroll_->verticalScrollBar();
        const int x = h->value() - delta.x();
        const int y = v->value() - delta.y();
        const QSize grow(std::max(0, x - h->maximum()), std::max(0, y - v->maximum()));
        if (grow.width() > 0 || grow.height() > 0) canvas_->setMinimumSize(canvas_->size() + grow);
        h->setValue(x);
        v->setValue(y);
        return true;
    }
    if (type == QEvent::MouseButtonRelease && mouse->button() == Qt::MiddleButton) {
        panning_ = false;
        canvas_->unsetCursor();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void MetricsBoard::tick() {
    const m::Board* b = board();
    if (!b || !running_ || !isVisible()) return;
    const QDateTime now = QDateTime::currentDateTime();
    for (const m::Object& o : b->objects) {
        if (!m::showsData(o.kind) || o.refresh != m::Refresh::Interval || loading_.contains(o.id)) continue;
        const QDateTime last = lastRun_.value(o.id);
        if (!last.isValid() || last.msecsTo(now) >= qint64(o.interval) * 1000 - kTickMs / 2) refresh(o.id, false);
    }
}

QHash<QString, m::Value> MetricsBoard::valuesFor(const QString& id) const {
    QHash<QString, m::Value> out;
    const m::Board* b = BoardStore::instance().find(boardId_);
    if (!b) return out;
    for (const m::Object* s : b->sources(id))
        if ((s->kind == m::Kind::Input || s->kind == m::Kind::Dropdown) && !s->name.isEmpty()) out.insert(s->name, {s->value, s->asSqlText});
    return out;
}

// One run at a time per object: a slow query on a fast schedule never piles up.
void MetricsBoard::refresh(const QString& id, bool asked) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o || o->sql.trimmed().isEmpty() || loading_.contains(id)) return;
    const m::Prepared prepared = m::prepare(o->sql, valuesFor(id));
    if (!prepared.missing.isEmpty()) {
        if (ObjectFrame* f = frames_.value(id)) f->showMessage(tr("Link a control named %1 to fill $%1.").arg(prepared.missing.first()), true);
        return;
    }
    // A refresh asked for reads the saved connections again; one on the clock uses
    // what it read last, unless one was saved since.
    const Target target = targetFor(id, asked);
    guard(id, target, prepared.sql, asked, [this, id, target, prepared, asked] { run(id, target, prepared, !asked); });
}

MetricsBoard::Target MetricsBoard::targetFor(const QString& id, bool fresh) {
    Target t;
    t.key = kWorkspace;
    t.mode = params_.profile.safeMode;
    t.where = params_.profile.name;
    const m::Board* b = board();
    if (!b) return t;
    for (const m::Object* s : b->sources(id)) {
        if (s->kind != m::Kind::Connection || s->profileId.isEmpty()) continue;
        t.profileId = s->profileId;
        t.database = s->database;
        t.key = s->profileId + u'/' + s->database;
        t.missing = true;
        for (const rowan::ConnectionProfile& p : profiles(fresh))
            if (p.id == s->profileId) {
                t.missing = false;
                t.mode = p.safeMode;
                t.where = p.name;
            }
    }
    return t;
}

// Safe Mode judges the text as it goes to the server, not as written in the object's
// settings: a value set to go in as SQL text can carry a write, or a second statement.
void MetricsBoard::guard(const QString& id, const Target& target, const QString& sql, bool asked, std::function<void()> send) {
    if (target.missing) {
        if (ObjectFrame* f = frames_.value(id)) f->showMessage(tr("The connection it's linked to is no longer saved."), true);
        return;
    }
    const bool plain = rowan::sqlscript::isPlainQuery(sql);
    if (!rowan::safeModeAsks(target.mode, plain)) {
        send();
        return;
    }
    if (!asked) {
        if (ObjectFrame* f = frames_.value(id))
            f->showMessage(plain ? tr("%1 asks before every query, so this one runs only when you refresh it.")
                                       .arg(connectiontags::safeModeTitle(target.mode))
                                 : tr("This query changes data, so under Safe Mode it runs only when you refresh it."),
                           true);
        return;
    }
    QString shown = sql.simplified();
    constexpr int kShownChars = 160;
    if (shown.size() > kShownChars) shown = shown.left(kShownChars) + QStringLiteral("…");
    const QString title = tr("Send this to %1?").arg(target.where);
    const QStringList buttons{tr("Cancel"), tr("Send")};
    const auto done = [send = std::move(send)](int choice) {
        if (choice == 1) send();
    };
    if (!rowan::safeModeWantsPassword(target.mode)) {
        confirm_->ask(title, shown, buttons, done);
        return;
    }
    confirm_->askSafeMode(title, shown, target.where, target.mode, passwords_.value(target.key), tr("send"), buttons, done);
}

void MetricsBoard::run(const QString& id, const Target& target, const m::Prepared& prepared, bool scheduled) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o || loading_.contains(id)) return;
    Session* session = sessionFor(target);
    if (!session) return;
    const int runId = nextRun_++;
    runs_.insert(runId, id);
    runKeys_.insert(runId, target.key);
    loading_.insert(id);
    lastRun_.insert(id, QDateTime::currentDateTime());
    if (ObjectFrame* f = frames_.value(id)) f->setBusy(true);
    rowan::SqlStatement statement;
    statement.text = prepared.sql;
    statement.params = prepared.params;
    statement.written = o->sql;
    // Every second for an hour would be thousands of console lines; the clock's runs
    // stay out of it, and one asked for shows as usual.
    if (scheduled) session->runInBackground(runId, {statement}, true);
    else session->runScript(runId, {statement}, true);
}

const QList<rowan::ConnectionProfile>& MetricsBoard::profiles(bool fresh) {
    if (fresh || !profilesRead_ || profilesRevision_ != rowan::ProfileStore::revision()) {
        profilesRevision_ = rowan::ProfileStore::revision();
        profiles_ = rowan::ProfileStore().load();
        ++profileReads_;
        profilesRead_ = true;
        // A Connection object's session opened on settings that changed since opens again.
        for (const QString& key : opened_.keys()) {
            const rowan::ConnectionProfile was = opened_.value(key);
            bool same = false;
            for (const rowan::ConnectionProfile& p : profiles_)
                if (p.id == was.id) {
                    rowan::ConnectionProfile now = p;
                    if (!key.section(u'/', 1).isEmpty()) now.database = key.section(u'/', 1);
                    same = sessionPart(now) == sessionPart(was);
                }
            if (!same) dropSession(key);
        }
    }
    return profiles_;
}

// The workspace's connection, or the one a linked Connection object names; one
// each, kept until what it opened with changes, opened on first use.
Session* MetricsBoard::sessionFor(const Target& target) {
    if (Session* s = sessions_.value(target.key)) return s;
    auto* session = new Session(factory_, this);
    const QString key = target.key;
    sessions_.insert(key, session);
    connect(session, &Session::statementFinished, this, [this](const rowan::QueryResult& r) {
        const QString id = runs_.value(r.runId);
        if (ObjectFrame* f = frames_.value(id)) {
            f->showResult(r);
            f->setBusy(false);
        }
        if (!r.error.isEmpty()) errors_.insert(id, r.error);
        else errors_.remove(id);
    });
    connect(session, &Session::runFinished, this, [this](int runId) {
        const QString id = runs_.take(runId);
        runKeys_.remove(runId);
        loading_.remove(id);
        if (ObjectFrame* f = frames_.value(id)) f->setBusy(false);
    });
    connect(session, &Session::openFailed, this, [this, key](const QString& error) {
        // Whatever was waiting on it says why, and the next refresh tries again.
        for (auto it = runKeys_.begin(); it != runKeys_.end();) {
            if (it.value() != key) {
                ++it;
                continue;
            }
            const QString id = runs_.take(it.key());
            if (ObjectFrame* f = frames_.value(id)) {
                f->showMessage(error.section(u'\n', 0, 0), true);
                f->setBusy(false);
            }
            loading_.remove(id);
            errors_.insert(id, error);
            it = runKeys_.erase(it);
        }
        opened_.remove(key);
        if (Session* s = sessions_.take(key)) s->deleteLater();
    });
    openOn(session, target);
    return session;
}

// Opens a session on a target: the workspace's settings as they are now, or the
// saved connection's, its secrets fetched first.
void MetricsBoard::openOn(Session* session, const Target& target) {
    if (target.profileId.isEmpty()) {
        session->open(params_);
        return;
    }
    rowan::ConnectionProfile profile;
    for (const rowan::ConnectionProfile& p : profiles(true))  // opening one: as saved now
        if (p.id == target.profileId) profile = p;
    if (!target.database.isEmpty()) profile.database = target.database;
    if (sessions_.value(target.key) == session) opened_.insert(target.key, profile);
    QPointer<Session> guard(session);
    const QString key = target.key;
    WelcomeWindow::prepare(profile, host_, [this, guard, key](std::optional<rowan::ConnectParams> params, const QString& error) {
        if (!guard) return;
        if (params) passwords_.insert(key, params->password);  // for Safe Mode's question
        if (params) guard->open(*params);
        else emit guard->openFailed(error.isEmpty() ? tr("Not connected.") : error);
    });
}

// A control sends: its value to the objects it's linked to, which load again; a
// button sends an event; an exporter or importer does its job.
void MetricsBoard::submit(const QString& id) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o) return;
    if (o->kind == m::Kind::Exporter) {
        exportFrom(id);
        return;
    }
    if (o->kind == m::Kind::Importer) {
        if (importer_) importer_(o->format, o->table);
        return;
    }
    for (const m::Object* t : b->targets(id)) {
        if (m::showsData(t->kind) && t->refresh == m::Refresh::OnEvent) refresh(t->id);
        else if (m::showsData(t->kind)) refresh(t->id);
        else if (m::isControl(t->kind) && t->submit == m::Submit::Event) submit(t->id);
        else if (t->kind == m::Kind::Exporter || t->kind == m::Kind::Importer) submit(t->id);
    }
}

// Exporter: its query's every row to a file, on a connection of its own.
void MetricsBoard::exportFrom(const QString& id) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o || exporting_.contains(id)) return;
    ObjectFrame* f = frames_.value(id);
    if (o->sql.trimmed().isEmpty()) {
        if (f) f->showMessage(tr("Click the title to add the query it exports."), true);
        return;
    }
    // Four formats: CSV, JSON, SQL (INSERTs) and Excel.
    const QString format = QStringList{QStringLiteral("csv"), QStringLiteral("json"), QStringLiteral("sql"), QStringLiteral("excel")}.contains(o->format)
                               ? o->format
                               : QStringLiteral("csv");
    const QString extension = format == u"excel" ? QStringLiteral("xlsx") : format;
    const m::Prepared prepared = m::prepare(o->sql, valuesFor(id));
    if (!prepared.missing.isEmpty()) {
        if (f) f->showMessage(tr("Link a control named %1 to fill $%1.").arg(prepared.missing.first()), true);
        return;
    }
    const QString path = exportChooser()(o->label + u'.' + extension, format);
    if (path.isEmpty()) return;
    // A click or a button's event: asked for, so Safe Mode asks rather than refuses.
    const Target target = targetFor(id, true);
    guard(id, target, prepared.sql, true, [this, id, target, path, format, prepared] { exportTo(id, target, path, format, prepared); });
}

void MetricsBoard::exportTo(const QString& id, const Target& target, const QString& path, const QString& format, const m::Prepared& prepared) {
    const m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o || exporting_.contains(id)) return;
    exporting_.insert(id);
    auto* session = new Session(factory_, this);
    QString source = params_.profile.name + QStringLiteral(" · ") + params_.profile.database;
    if (!target.profileId.isEmpty())
        for (const rowan::ConnectionProfile& p : profiles(false))
            if (p.id == target.profileId) source = p.name + QStringLiteral(" · ") + (target.database.isEmpty() ? p.database : target.database);
    QPointer<Job> job = JobCenter::instance().start(Job::Kind::Export, tr("Export %1 to %2").arg(o->label, QFileInfo(path).fileName()), source, host_);
    job->setStopper([session] { session->cancelExport(); });
    const auto done = [this, id, session, job, path](bool ok, const QString& message) {
        exporting_.remove(id);
        if (ObjectFrame* frame = frames_.value(id)) frame->showMessage(message, !ok);
        if (job) job->finish(ok ? Job::State::Done : Job::State::Failed, message, ok ? QFileInfo(path).absolutePath() : QString());
        session->deleteLater();
    };
    connect(session, &Session::openFailed, this, [done](const QString& error) { done(false, error.section(u'\n', 0, 0)); });
    // Excel's timestamptz columns are wall time in the grid's zone, named in the
    // header; the server's zone comes first, from SHOW TimeZone.
    const bool local = GridOptions::instance().timeZone() == GridOptions::TimeZone::Local;
    auto zone = std::make_shared<QString>(local ? QString::fromUtf8(QTimeZone::systemTimeZoneId()) : QString());
    const QString into = o->table;
    connect(session, &Session::statementFinished, this, [session, path, format, done, zone, local, into](const rowan::QueryResult& r) {
        if (r.index == 0 && r.sql.startsWith(QLatin1String("SHOW TimeZone"))) {
            if (!local) *zone = r.rows.value(0).value(0);
            return;
        }
        if (!r.error.isEmpty()) {
            done(false, r.error.section(u'\n', 0, 0));
            return;
        }
        // The rows already here, then the rest of its cursor.
        rowan::ExportRequest request;
        request.path = path;
        request.format = format == u"json"    ? rowan::ExportRequest::Format::Json
                         : format == u"sql"   ? rowan::ExportRequest::Format::Sql
                         : format == u"excel" ? rowan::ExportRequest::Format::Excel
                                              : rowan::ExportRequest::Format::Csv;
        request.columns = r.columns;
        request.rows = r.rows;
        request.cursor = r.hasMore ? r.cursor : QString();
        request.csv = GeneralOptions::instance().csv();
        // SQL's INSERTs go into the table named in settings, else the query's own.
        request.into = !into.isEmpty() ? into : !r.source.name.isEmpty() ? r.source.schema + u'.' + r.source.name : QString();
        request.localTime = local;
        request.zone = *zone;
        session->exportRows(request);
    });
    connect(session, &Session::exported, this, [done](const rowan::ExportResult& r) {
        if (r.cancelled) done(false, tr("Stopped. Nothing was saved."));
        else if (!r.error.isEmpty()) done(false, r.error.section(u'\n', 0, 0));
        else done(true, tr("Exported %1 to %2.").arg(counted(r.rows, tr("1 row"), tr("%1 rows")), QFileInfo(r.path).fileName()));
    });
    openOn(session, target);
    rowan::SqlStatement zoneQuery;
    zoneQuery.text = QStringLiteral("SHOW TimeZone");
    rowan::SqlStatement statement;
    statement.text = prepared.sql;
    statement.params = prepared.params;
    session->runScript(1, format == u"excel" ? QList<rowan::SqlStatement>{zoneQuery, statement} : QList<rowan::SqlStatement>{statement}, true);
}

// --- Settings ------------------------------------------------------------------------

// Click an object: its settings, fields for its kind, applied on Done.
void MetricsBoard::edit(const QString& id) {
    m::Board* b = board();
    const m::Object* o = b ? b->find(id) : nullptr;
    if (!o) return;
    editing_ = id;
    // One object's settings at a time: the last one's page goes, so pages don't pile up.
    if (QWidget* old = settingsForm_) {
        old->hide();
        old->setParent(nullptr);  // out of the panel's layout now, gone on the next turn
        old->deleteLater();
    }
    auto* page = new QWidget;
    settingsForm_ = page;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    auto* title = new QLabel(m::kindName(o->kind), page);
    title->setFont(uikit::font(FontRole::Title));
    layout->addWidget(title);
    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(metric::s12);
    form->setVerticalSpacing(metric::s8);
    const auto field = [page](const QString& name, const QString& value) {
        auto* e = new QLineEdit(value, page);
        e->setObjectName(name);
        return e;
    };
    QLineEdit* label = field(QStringLiteral("MetricsLabel"), o->label);
    form->addRow(tr("Label"), label);
    SqlEditor* sql = nullptr;
    QLabel* sqlLabel = nullptr;
    QLineEdit *x = nullptr, *y = nullptr, *score = nullptr, *detail = nullptr, *name = nullptr, *table = nullptr, *database = nullptr;
    QComboBox *rate = nullptr, *sends = nullptr, *format = nullptr, *profile = nullptr;
    QCheckBox* asText = nullptr;
    QPlainTextEdit* choices = nullptr;
    const bool data = m::showsData(o->kind);
    if (data || o->kind == m::Kind::Dropdown || o->kind == m::Kind::Exporter) {
        // In a field's frame, on the fields' edges (they leave room around them for the
        // focus ring), its label beside the first line.
        auto* holder = new QWidget(page);
        auto* holderLayout = new QVBoxLayout(holder);
        holderLayout->setContentsMargins(metric::focusInset, metric::focusInset, metric::focusInset, metric::focusInset);
        auto* box = new QFrame(holder);
        box->setObjectName(QStringLiteral("MetricsSqlBox"));
        box->setProperty("codeField", true);
        box->setFixedHeight(kSqlHeight);
        holderLayout->addWidget(box);
        sql = new SqlEditor(box);
        sql->setObjectName(QStringLiteral("MetricsSql"));
        sql->setPlainText(o->sql);
        auto* boxLayout = new QVBoxLayout(box);
        boxLayout->setContentsMargins(kCodeFieldInset, kCodeFieldInset, kCodeFieldInset, kCodeFieldInset);
        boxLayout->addWidget(sql);
        sql->installEventFilter(this);  // the frame shows focus as a field does
        sqlLabel = new QLabel(o->kind == m::Kind::Dropdown ? tr("Choices from SQL") : tr("SQL"), page);
        sqlLabel->setObjectName(QStringLiteral("MetricsSqlLabel"));
        const int firstLine = metric::focusInset + metric::hairline + kCodeFieldInset + int(sql->document()->documentMargin()) +
                              (QFontMetrics(sql->font()).lineSpacing() - sqlLabel->fontMetrics().lineSpacing()) / 2;
        sqlLabel->setContentsMargins(0, firstLine, 0, 0);
        sqlLabel->setFixedHeight(kSqlHeight + 2 * metric::focusInset);
        sqlLabel->setBuddy(sql);
        form->addRow(sqlLabel, holder);
    }
    if (o->kind == m::Kind::Bar || o->kind == m::Kind::Line) {
        x = field(QStringLiteral("MetricsX"), o->x);
        y = field(QStringLiteral("MetricsY"), o->y.join(QStringLiteral(", ")));
        x->setPlaceholderText(tr("the first column that isn't a number"));
        y->setPlaceholderText(tr("the number columns, separated by commas"));
        form->addRow(tr("x-axis"), x);
        form->addRow(tr("y-axis"), y);
    }
    if (o->kind == m::Kind::Pie) {
        x = field(QStringLiteral("MetricsX"), o->x);
        y = field(QStringLiteral("MetricsY"), o->y.value(0));
        form->addRow(tr("label"), x);
        form->addRow(tr("value"), y);
    }
    if (o->kind == m::Kind::Score) {
        score = field(QStringLiteral("MetricsScore"), o->score);
        detail = field(QStringLiteral("MetricsDetail"), o->detail);
        score->setPlaceholderText(tr("the first column"));
        detail->setPlaceholderText(tr("the second column"));
        form->addRow(tr("Score"), score);
        form->addRow(tr("Detail"), detail);
    }
    if (data) {
        rate = new QComboBox(page);
        rate->setObjectName(QStringLiteral("MetricsRefresh"));
        for (int seconds : m::intervals()) rate->addItem(m::intervalName(seconds), seconds);
        rate->insertSeparator(rate->count());
        rate->addItem(tr("Refresh on Event"), -1);
        rate->addItem(tr("Do not auto refresh"), 0);
        rate->setCurrentIndex(rate->findData(o->refresh == m::Refresh::Interval ? o->interval : o->refresh == m::Refresh::OnEvent ? -1 : 0));
        form->addRow(tr("Refresh rate"), rate);
    }
    if (o->kind == m::Kind::Input || o->kind == m::Kind::Dropdown) {
        name = field(QStringLiteral("MetricsName"), o->name);
        form->addRow(tr("Name"), name);
        sends = new QComboBox(page);
        sends->setObjectName(QStringLiteral("MetricsSubmit"));
        if (o->kind == m::Kind::Input) {
            sends->addItem(tr("Submit on Enter"), int(m::Submit::Enter));
            sends->addItem(tr("Submit on End Editing"), int(m::Submit::EndEditing));
        } else {
            sends->addItem(tr("Submit on Value Change"), int(m::Submit::Change));
        }
        sends->addItem(tr("Submit on Event"), int(m::Submit::Event));
        sends->setCurrentIndex(std::max(0, sends->findData(int(o->submit))));
        form->addRow(tr("Submit"), sends);
        asText = new QCheckBox(tr("Insert as SQL text"), page);
        asText->setObjectName(QStringLiteral("MetricsAsText"));
        asText->setChecked(o->asSqlText);
        auto* note = new QLabel(o->kind == m::Kind::Dropdown
                                    ? tr("Pastes the chosen value into the query as written, for ORDER BY $%1 or a table name. Only the choices listed can go in.").arg(o->name)
                                    : tr("Pastes what's typed into the query as written, for things like ORDER BY $%1. Anything typed becomes SQL, so leave this off for values.").arg(o->name),
                                page);
        note->setWordWrap(true);
        note->setProperty("role", o->kind == m::Kind::Input ? "danger" : "secondary");
        auto* box = new QVBoxLayout;
        box->addWidget(asText);
        box->addWidget(note);
        form->addRow(QString(), box);
    }
    if (o->kind == m::Kind::Dropdown) {
        choices = new QPlainTextEdit(o->choices.join(u'\n'), page);
        choices->setObjectName(QStringLiteral("MetricsChoices"));
        choices->setPlaceholderText(tr("One choice a line; or leave empty and load them with SQL above."));
        choices->setFixedHeight(kSqlHeight / 2);
        form->addRow(tr("Choices"), choices);
    }
    if (o->kind == m::Kind::Exporter || o->kind == m::Kind::Importer) {
        format = new QComboBox(page);
        format->setObjectName(QStringLiteral("MetricsFormat"));
        if (o->kind == m::Kind::Exporter) {
            format->addItem(tr("CSV"), QStringLiteral("csv"));
            format->addItem(tr("JSON"), QStringLiteral("json"));
            format->addItem(tr("SQL"), QStringLiteral("sql"));
            format->addItem(tr("Excel"), QStringLiteral("excel"));
        } else {
            format->addItem(tr("CSV"), QStringLiteral("csv"));
            format->addItem(tr("JSON"), QStringLiteral("json"));
            format->addItem(tr("SQL Dump"), QStringLiteral("sql"));
        }
        format->setCurrentIndex(std::max(0, format->findData(o->format)));
        form->addRow(tr("Format"), format);
    }
    if (o->kind == m::Kind::Importer) {
        table = field(QStringLiteral("MetricsTable"), o->table);
        table->setPlaceholderText(tr("schema.table, or empty to choose in the wizard"));
        form->addRow(tr("Into"), table);
    }
    if (o->kind == m::Kind::Exporter) {
        table = field(QStringLiteral("MetricsTable"), o->table);
        table->setPlaceholderText(tr("the query's own table, when it has one"));
        form->addRow(tr("SQL inserts into"), table);
    }
    if (o->kind == m::Kind::Connection) {
        profile = new QComboBox(page);
        profile->setObjectName(QStringLiteral("MetricsProfile"));
        profile->addItem(tr("This workspace's connection"), QString());
        for (const rowan::ConnectionProfile& p : rowan::ProfileStore().load()) profile->addItem(p.name, p.id);
        profile->setCurrentIndex(std::max(0, profile->findData(o->profileId)));
        database = field(QStringLiteral("MetricsDatabase"), o->database);
        database->setPlaceholderText(tr("its own database"));
        form->addRow(tr("Connection"), profile);
        form->addRow(tr("Database"), database);
    }
    auto* fields = new QWidget;
    uikit::centerFormLabels(form);
    if (sqlLabel) sqlLabel->setAlignment(Qt::AlignRight | Qt::AlignTop);  // by the first line, not the middle of the box
    fields->setLayout(form);
    form->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new uikit::SheetBody(fields, page), 1);
    auto* remove = new QPushButton(tr("Delete"), page);
    remove->setObjectName(QStringLiteral("MetricsDelete"));
    markDestructive(remove);
    auto* cancel = new QPushButton(tr("Cancel"), page);
    cancel->setObjectName(QStringLiteral("MetricsCancel"));
    auto* done = new QPushButton(tr("OK"), page);
    done->setObjectName(QStringLiteral("MetricsDone"));
    done->setProperty("primary", true);
    done->setDefault(true);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(remove);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(done);
    layout->addLayout(buttons);
    settings_->setContent(page);

    connect(cancel, &QPushButton::clicked, settings_, &uikit::SlidePanel::slideClosed);  // nothing applied
    connect(remove, &QPushButton::clicked, this, [this, id] { askRemove(id); });
    connect(done, &QPushButton::clicked, this, [=, this] {
        m::Board* board = this->board();
        m::Object* obj = board ? board->find(id) : nullptr;
        if (!obj) return;
        obj->label = label->text().trimmed().isEmpty() ? obj->label : label->text().trimmed();
        if (sql) obj->sql = sql->toPlainText().trimmed();
        if (x) obj->x = x->text().trimmed();
        if (y) {
            obj->y.clear();
            for (const QString& part : y->text().split(u',', Qt::SkipEmptyParts)) obj->y.append(part.trimmed());
        }
        if (score) obj->score = score->text().trimmed();
        if (detail) obj->detail = detail->text().trimmed();
        if (rate) {
            const int v = rate->currentData().toInt();
            obj->refresh = v > 0 ? m::Refresh::Interval : v < 0 ? m::Refresh::OnEvent : m::Refresh::Manual;
            if (v > 0) obj->interval = v;
        }
        if (name) obj->name = name->text().trimmed();
        if (sends) obj->submit = m::Submit(sends->currentData().toInt());
        if (asText) obj->asSqlText = asText->isChecked();
        if (choices) obj->choices = choices->toPlainText().split(u'\n', Qt::SkipEmptyParts);
        if (format) obj->format = format->currentData().toString();
        if (table) obj->table = table->text().trimmed();
        if (profile) obj->profileId = profile->currentData().toString();
        if (database) obj->database = database->text().trimmed();
        settings_->slideClosed();
        objectChanged(id);
        if (m::showsData(obj->kind) || (obj->kind == m::Kind::Dropdown && !obj->sql.isEmpty())) refresh(id);
    });
    settings_->slideOpen();
    label->setFocus();
}
