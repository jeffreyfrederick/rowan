#include "TagsSheet.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "ConnectionTags.h"
#include "uikit/ColorSwatches.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Theme;
namespace metric = uikit::metric;

namespace {
constexpr int kMaxTagLength = 24;  // as the connection form's tag names
}

TagsSheet::TagsSheet(uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host), list_(new QWidget), rows_(new QVBoxLayout(list_)), name_(new QLineEdit) {
    setObjectName(QStringLiteral("TagsSheet"));
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    auto* title = new QLabel(tr("Tags"), content);
    title->setFont(uikit::font(FontRole::Title));
    auto* line = new QLabel(tr("A tag brings its color and Safe Mode to a connection. Colors change here; Safe Mode is set on each connection."),
                            content);
    line->setProperty("role", "secondary");
    line->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(line);
    list_->setParent(content);
    rows_->setContentsMargins(0, metric::s8, 0, metric::s8);
    rows_->setSpacing(metric::s4);
    layout->addWidget(new uikit::SheetBody(list_, content), 1);

    name_->setParent(content);
    name_->setObjectName(QStringLiteral("NewTagName"));
    name_->setPlaceholderText(tr("New tag"));
    name_->setMaxLength(kMaxTagLength);
    auto* add = new QPushButton(tr("Add"), content);
    add->setObjectName(QStringLiteral("AddTag"));
    auto* addRow = new QHBoxLayout;
    addRow->addWidget(name_, 1);
    addRow->addWidget(add);
    layout->addLayout(addRow);
    note_ = new QLabel(content);
    note_->setObjectName(QStringLiteral("TagNote"));
    note_->setProperty("role", "secondary");
    note_->setFont(uikit::font(FontRole::Status));
    note_->hide();
    layout->addWidget(note_);
    connect(name_, &QLineEdit::textEdited, note_, &QWidget::hide);

    auto* restore = new QPushButton(tr("Restore Default Tags"), content);
    restore->setObjectName(QStringLiteral("RestoreDefaultTags"));
    auto* done = new QPushButton(tr("Done"), content);
    done->setProperty("primary", true);
    done->setObjectName(QStringLiteral("TagsDone"));
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(restore);
    buttons->addStretch();
    buttons->addWidget(done);
    layout->addSpacing(metric::s8);
    layout->addLayout(buttons);
    setContent(content);

    connect(add, &QPushButton::clicked, this, &TagsSheet::add);
    connect(name_, &QLineEdit::returnPressed, this, &TagsSheet::add);
    connect(restore, &QPushButton::clicked, this, [this] {
        connectiontags::restoreBuiltIns();
        fill();
        emit changed();
    });
    connect(done, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
}

void TagsSheet::present() {
    fill();
    name_->clear();
    note_->hide();
    slideOpen();
}

// A row a tag: its name, its color as swatches, Default Color for a recolored built-in, Remove.
void TagsSheet::fill() {
    while (QLayoutItem* item = rows_->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    const QStringList colors = Theme::tagNames();
    for (const connectiontags::Tag& tag : connectiontags::all()) {
        auto* row = new QWidget(list_);
        row->setObjectName(QStringLiteral("TagRow"));
        row->setProperty("tag", tag.name);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(metric::s8);
        auto* name = new QLabel(tag.name, row);
        name->setMinimumWidth(name->fontMetrics().horizontalAdvance(QLatin1Char('M')) * 8);
        auto* swatches = new uikit::ColorSwatches(row);
        swatches->setObjectName(QStringLiteral("TagColor"));
        QList<uikit::ColorSwatches::Choice> choices;
        for (const QString& c : colors) {
            QString label = c;
            label[0] = label[0].toUpper();
            choices.append({Theme::instance().tagColor(c), label});
        }
        swatches->setChoices(choices);
        swatches->setCurrentIndex(int(colors.indexOf(tag.color)));
        connect(swatches, &uikit::ColorSwatches::currentChanged, this, [this, name = tag.name, colors](int index) {
            connectiontags::setColor(name, colors.value(index));
            QTimer::singleShot(0, this, &TagsSheet::fill);  // Default Color shows or goes
            emit changed();
        });
        h->addWidget(name);
        h->addWidget(swatches);
        h->addStretch(1);
        const QString own = connectiontags::defaultColor(tag.name);
        if (tag.builtIn && !own.isEmpty() && own != tag.color) {
            auto* reset = new QPushButton(tr("Default Color"), row);
            reset->setObjectName(QStringLiteral("TagDefaultColor"));
            reset->setProperty("role", "link");
            connect(reset, &QPushButton::clicked, this, [this, name = tag.name, own] {
                connectiontags::setColor(name, own);
                QTimer::singleShot(0, this, &TagsSheet::fill);
                emit changed();
            });
            h->addWidget(reset);
        }
        auto* remove = new QPushButton(tr("Remove"), row);
        remove->setObjectName(QStringLiteral("RemoveTag"));
        remove->setProperty("role", "link");
        connect(remove, &QPushButton::clicked, this, [this, name = tag.name] {
            connectiontags::remove(name);
            QTimer::singleShot(0, this, &TagsSheet::fill);
            emit changed();
        });
        h->addWidget(remove);
        rows_->addWidget(row);
    }
}

// A new tag in the next color along; Silent until a connection says otherwise.
QString TagsSheet::note() const { return note_->isHidden() ? QString() : note_->text(); }

void TagsSheet::add() {
    const QString name = name_->text().trimmed();
    if (name.isEmpty()) return;
    if (const connectiontags::Tag existing = connectiontags::find(name); !existing.name.isEmpty()) {
        note_->setText(tr("There's already a tag named %1.").arg(existing.name));
        note_->show();
        name_->selectAll();
        return;
    }
    note_->hide();
    const QStringList colors = Theme::tagNames();
    connectiontags::save({name, colors.value(int(connectiontags::all().size()) % colors.size()), rowan::SafeMode::Silent, false, false});
    name_->clear();
    fill();
    emit changed();
}
