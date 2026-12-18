// Dev gallery: every restyled control in one window, for side-by-side checks.
//   uikit-gallery [--theme light|dark] [--grab out.png] [--popup menu|combo|tip]
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCommandLineParser>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include "uikit/EmptyState.h"
#include "uikit/FramelessWindow.h"
#include "uikit/IconButton.h"
#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Sidebar.h"
#include "uikit/StatusBar.h"
#include "uikit/Switch.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"

using namespace uikit;

namespace {

QStandardItem* row(const QString& label, const QString& icon, const QString& count = {}) {
    auto* item = new QStandardItem(label);
    item->setData(icon, sidebar::IconRole);
    item->setData(count, sidebar::CountRole);
    return item;
}

QStandardItem* section(const QString& label) {
    auto* item = new QStandardItem(label);
    item->setData(true, sidebar::SectionRole);
    item->setFlags(Qt::ItemIsEnabled);
    return item;
}

QWidget* buildSidebar(QWidget* parent) {
    auto* tree = new SidebarTree(parent);
    auto* model = new QStandardItemModel(tree);
    model->appendRow(section(QStringLiteral("Connections")));
    auto* prod = row(QStringLiteral("prod-db"), QStringLiteral("database"));
    model->appendRow(prod);
    model->appendRow(row(QStringLiteral("staging"), QStringLiteral("database")));
    model->appendRow(section(QStringLiteral("Tables")));
    auto* orders = row(QStringLiteral("orders"), QStringLiteral("table-2"), QStringLiteral("1.2M"));
    model->appendRow(orders);
    model->appendRow(row(QStringLiteral("customers"), QStringLiteral("table-2"), QStringLiteral("48K")));
    model->appendRow(row(QStringLiteral("products"), QStringLiteral("table-2"), QStringLiteral("2.1K")));
    auto* views = row(QStringLiteral("Views"), QStringLiteral("eye"), QStringLiteral("2"));
    views->appendRow(row(QStringLiteral("daily_sales"), QStringLiteral("eye")));
    views->appendRow(row(QStringLiteral("top_customers"), QStringLiteral("eye")));
    model->appendRow(views);
    tree->setModel(model);
    tree->expandAll();
    tree->setCurrentIndex(orders->index());
    return tree;
}

QWidget* buildTable(QWidget* parent) {
    auto* table = new QTableWidget(200, 4, parent);
    table->setHorizontalHeaderLabels({"id", "customer", "status", "total"});
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(metric::rowGrid);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setFont(uikit::font(FontRole::Data));
    table->setFrameShape(QFrame::NoFrame);
    const char* names[] = {"Ana Ruiz", "Tom Ng", "Lee Park", "Mia Cho"};
    const char* states[] = {"paid", "shipped", "paid", "refunded"};
    for (int r = 0; r < 200; ++r) {
        table->setItem(r, 0, new QTableWidgetItem(QString::number(1041 + r)));
        table->setItem(r, 1, new QTableWidgetItem(names[r % 4]));
        table->setItem(r, 2, new QTableWidgetItem(states[r % 4]));
        auto* total = new QTableWidgetItem(QString::number(12.5 + r * 7.25, 'f', 2));
        total->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table->setItem(r, 3, total);
    }
    return table;
}

QWidget* buildControls(QWidget* parent, QComboBox** comboOut, QPushButton** tipOut) {
    auto* page = new QWidget(parent);
    auto* form = new QFormLayout(page);
    form->setContentsMargins(metric::s24, metric::s16, metric::s24, metric::s16);
    form->setHorizontalSpacing(metric::s16);
    form->setVerticalSpacing(metric::s4);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    auto* buttons = new QHBoxLayout;
    auto* primary = new QPushButton(QStringLiteral("Commit"), page);
    primary->setProperty("primary", true);
    auto* secondary = new QPushButton(QStringLiteral("Discard"), page);
    secondary->setToolTip(QStringLiteral("Drop every pending change"));
    auto* disabled = new QPushButton(QStringLiteral("Disabled"), page);
    disabled->setEnabled(false);
    buttons->addWidget(primary);
    buttons->addWidget(secondary);
    buttons->addWidget(disabled);
    buttons->addStretch();
    form->addRow(QStringLiteral("Buttons"), buttons);
    *tipOut = secondary;

    auto* field = new QLineEdit(page);
    field->setPlaceholderText(QStringLiteral("localhost"));
    form->addRow(QStringLiteral("Text field"), field);

    auto* combo = new QComboBox(page);
    combo->addItems({"Require SSL", "Verify CA", "Verify Full", "Disable"});
    form->addRow(QStringLiteral("Pop-up button"), combo);
    *comboOut = combo;

    auto* spin = new QSpinBox(page);
    spin->setRange(1, 65535);
    spin->setValue(5432);
    form->addRow(QStringLiteral("Stepper"), spin);

    auto* checks = new QHBoxLayout;
    auto* on = new QCheckBox(QStringLiteral("On"), page);
    on->setChecked(true);
    auto* off = new QCheckBox(QStringLiteral("Off"), page);
    auto* mixed = new QCheckBox(QStringLiteral("Mixed"), page);
    mixed->setTristate(true);
    mixed->setCheckState(Qt::PartiallyChecked);
    auto* radio = new QRadioButton(QStringLiteral("Radio"), page);
    radio->setChecked(true);
    auto* sw = new Switch(page);
    sw->setChecked(true);
    for (QWidget* w : std::initializer_list<QWidget*>{on, off, mixed, radio, sw}) checks->addWidget(w);
    checks->addStretch();
    form->addRow(QStringLiteral("Toggles"), checks);

    auto* progress = new QProgressBar(page);
    progress->setValue(62);
    form->addRow(QStringLiteral("Progress"), progress);
    return page;
}

}  // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("RowanGallery"));
    QApplication::setApplicationName(QStringLiteral("uikit-gallery"));

    QCommandLineParser parser;
    parser.addOption({"theme", "light or dark", "name"});
    parser.addOption({"grab", "save a window grab and quit", "file"});
    parser.addOption({"popup", "open menu, combo or tip", "name"});
    parser.process(app);

    Theme& theme = Theme::instance();
    theme.install(app);
    if (parser.value("theme") == "light") theme.setAppearance(Theme::Appearance::Light);
    else if (parser.value("theme") == "dark") theme.setAppearance(Theme::Appearance::Dark);
    else theme.setAppearance(Theme::Appearance::System);

    FramelessWindow window;
    window.setWindowTitle(QStringLiteral("Gallery"));

    auto* menu = new QMenu(&window);
    menu->addAction(icons::icon("plug", color(Token::TextSecondary)), QStringLiteral("New Connection"),
                    QKeySequence(Qt::CTRL | Qt::Key_N));
    menu->addAction(QStringLiteral("Command Palette"), QKeySequence(Qt::CTRL | Qt::Key_K));
    auto* disabledItem = menu->addAction(QStringLiteral("Commit"), QKeySequence(Qt::CTRL | Qt::Key_S));
    disabledItem->setEnabled(false);
    menu->addSeparator();
    auto* appearance = menu->addMenu(QStringLiteral("Appearance"));
    auto* toggle = appearance->addAction(QStringLiteral("Dark"));
    toggle->setCheckable(true);
    toggle->setChecked(theme.isDark());
    QObject::connect(toggle, &QAction::toggled, &theme, [&theme](bool dark) {
        theme.setAppearance(dark ? Theme::Appearance::Dark : Theme::Appearance::Light);
    });

    TitleBar* bar = window.titleBar();
    bar->setAppMenu(menu);
    bar->setWordmark(QStringLiteral("Rowan"));
    bar->setBreadcrumb({"prod-db", "public", "orders"});
    bar->setCenterWidget(new SegmentedControl({"Data", "Structure", "Query"}, bar));
    bar->addAction(new IconButton("play", QStringLiteral("Run"), bar));
    bar->addAction(new IconButton("refresh-cw", QStringLiteral("Refresh"), bar));
    bar->addAction(new ToolSeparator(bar));
    bar->addAction(new SearchField(bar));

    window.sidebar()->setContent(buildSidebar(&window));

    QComboBox* combo = nullptr;
    QPushButton* tipTarget = nullptr;
    auto* split = new QSplitter(Qt::Vertical, &window);
    split->addWidget(buildTable(split));
    split->addWidget(buildControls(split, &combo, &tipTarget));
    split->setSizes({320, 360});
    window.setContent(split);

    window.statusBar()->setInfo(QStringLiteral("prod-db · PostgreSQL 17 · 1,204,331 rows · 38 ms"));
    window.statusBar()->setState(QStringLiteral("Connected"), StatusBar::State::Good);

    window.resize(1180, 740);
    window.show();

    const QString popup = parser.value("popup");
    if (popup == "menu") QTimer::singleShot(400, bar, &TitleBar::showAppMenu);
    if (popup == "combo") QTimer::singleShot(400, combo, &QComboBox::showPopup);
    if (popup == "tip")
        QTimer::singleShot(400, tipTarget, [tipTarget] {
            QToolTip::showText(tipTarget->mapToGlobal(QPoint(0, tipTarget->height())), tipTarget->toolTip());
        });

    if (parser.isSet("grab")) {
        const QString file = parser.value("grab");
        QTimer::singleShot(500, &window, [&window, file] {
            window.grab().save(file);
            QApplication::quit();
        });
    }
    return app.exec();
}
