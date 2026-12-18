#include "ForeignKeySheet.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "QuerySheets.h"
#include "uikit/Theme.h"

using uikit::FontRole;
namespace metric = uikit::metric;

namespace {

const QStringList kActions = {"NO ACTION", "RESTRICT", "CASCADE", "SET NULL", "SET DEFAULT"};
constexpr int kSheetFieldChars = 28;

QStringList splitNames(const QString& text) {
    QStringList out;
    for (const QString& part : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
        if (!part.trimmed().isEmpty()) out.append(part.trimmed());
    return out;
}

}  // namespace

ForeignKeySheet::ForeignKeySheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    setObjectName(QStringLiteral("ForeignKeySheet"));
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    title_ = new QLabel(content);
    title_->setFont(uikit::font(FontRole::Title));

    name_ = new QLineEdit(content);
    name_->setObjectName(QStringLiteral("ForeignKeyName"));
    name_->setPlaceholderText(tr("Named by the server"));
    columns_ = new QLineEdit(content);
    columns_->setObjectName(QStringLiteral("ForeignKeyColumns"));
    columns_->setPlaceholderText(tr("Columns here, separated by commas"));
    table_ = new QComboBox(content);
    table_->setObjectName(QStringLiteral("ForeignKeyTable"));
    table_->setEditable(true);
    table_->setInsertPolicy(QComboBox::NoInsert);
    table_->setMinimumContentsLength(kSheetFieldChars);
    referenced_ = new QComboBox(content);
    referenced_->setObjectName(QStringLiteral("ForeignKeyReferenced"));
    referenced_->setEditable(true);
    referenced_->setInsertPolicy(QComboBox::NoInsert);
    onUpdate_ = new QComboBox(content);
    onUpdate_->setObjectName(QStringLiteral("ForeignKeyOnUpdate"));
    onUpdate_->addItems(kActions);
    onDelete_ = new QComboBox(content);
    onDelete_->setObjectName(QStringLiteral("ForeignKeyOnDelete"));
    onDelete_->addItems(kActions);

    auto* group = new uikit::FormGroup(content);
    group->addRow(tr("Columns"), columns_);
    group->addRow(tr("Referenced Table"), table_);
    group->addRow(tr("Referenced Columns"), referenced_);
    group->addRow(tr("On Update"), onUpdate_);
    group->addRow(tr("On Delete"), onDelete_);
    group->addRow(tr("Name"), name_);

    delete_ = new QPushButton(tr("Delete"), content);
    delete_->setObjectName(QStringLiteral("ForeignKeyDelete"));
    markDestructive(delete_);
    auto* cancel = new QPushButton(tr("Cancel"), content);
    save_ = new QPushButton(tr("OK"), content);
    save_->setObjectName(QStringLiteral("ForeignKeySave"));
    save_->setProperty("primary", true);
    save_->setDefault(true);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(delete_);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(save_);
    layout->addWidget(title_);
    layout->addWidget(group);
    layout->addLayout(buttons);
    setContent(content);

    connect(table_, &QComboBox::currentTextChanged, this, [this] {
        fillReferenced();
        validate();
    });
    connect(referenced_, &QComboBox::currentTextChanged, this, &ForeignKeySheet::validate);
    connect(columns_, &QLineEdit::textChanged, this, &ForeignKeySheet::validate);
    connect(cancel, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(delete_, &QPushButton::clicked, this, [this] {
        const auto done = std::exchange(done_, {});
        slideClosed();
        if (done) done(std::nullopt);
    });
    connect(save_, &QPushButton::clicked, this, [this] {
        rowan::ConstraintInfo key;
        key.kind = rowan::ConstraintInfo::Kind::ForeignKey;
        key.name = name_->text().trimmed();
        key.columns = splitNames(columns_->text());
        const QString target = table_->currentText().trimmed();
        key.target = target.contains(QLatin1Char('.')) ? rowan::TableRef{target.section(QLatin1Char('.'), 0, 0),
                                                                         target.section(QLatin1Char('.'), 1)}
                                                       : rowan::TableRef{table_ref_.schema, target};
        key.references = key.target.schema + QLatin1Char('.') + key.target.name;
        key.referencedColumns = splitNames(referenced_->currentText());
        key.onUpdate = onUpdate_->currentText();
        key.onDelete = onDelete_->currentText();
        const auto done = std::exchange(done_, {});
        slideClosed();
        if (done) done(key);
    });
}

void ForeignKeySheet::present(const rowan::TableRef& table, const rowan::ConstraintInfo& key, bool existing,
                              std::shared_ptr<const rowan::Catalog> catalog,
                              std::function<void(std::optional<rowan::ConstraintInfo>)> done) {
    table_ref_ = table;
    catalog_ = std::move(catalog);
    done_ = std::move(done);
    title_->setText(existing ? tr("Foreign Key") : tr("New Foreign Key"));
    name_->setText(key.name);
    columns_->setText(key.columns.join(QStringLiteral(", ")));
    // Every table it could point at, this schema's first.
    table_->blockSignals(true);
    table_->clear();
    if (catalog_) {
        QStringList here, elsewhere;
        for (const rowan::CatalogTable& t : catalog_->tables) {
            if (t.kind != rowan::TableInfo::Kind::Table) continue;
            (t.ref.schema == table.schema ? here : elsewhere).append(t.ref.schema + QLatin1Char('.') + t.ref.name);
        }
        here.sort();
        elsewhere.sort();
        table_->addItems(here + elsewhere);
    }
    table_->setCurrentText(key.target.name.isEmpty() ? QString() : key.target.schema + QLatin1Char('.') + key.target.name);
    table_->blockSignals(false);
    fillReferenced();
    if (!key.referencedColumns.isEmpty()) referenced_->setCurrentText(key.referencedColumns.join(QStringLiteral(", ")));
    onUpdate_->setCurrentText(key.onUpdate.isEmpty() ? QStringLiteral("NO ACTION") : key.onUpdate);
    onDelete_->setCurrentText(key.onDelete.isEmpty() ? QStringLiteral("NO ACTION") : key.onDelete);
    delete_->setVisible(existing);
    validate();
    slideOpen();
}

// Its columns: the referenced table's, key columns first, as most keys point at a key.
void ForeignKeySheet::fillReferenced() {
    const QString target = table_->currentText().trimmed();
    referenced_->blockSignals(true);
    const QString kept = referenced_->currentText();
    referenced_->clear();
    if (catalog_) {
        for (const rowan::CatalogTable& t : catalog_->tables) {
            if (t.ref.schema + QLatin1Char('.') + t.ref.name != target && t.ref.name != target) continue;
            for (const rowan::CatalogColumn& column : t.columns) referenced_->addItem(column.name);
            break;
        }
    }
    const int id = referenced_->findText(QStringLiteral("id"));
    referenced_->setCurrentIndex(qMax(0, id));
    if (!kept.isEmpty() && referenced_->findText(kept) >= 0) referenced_->setCurrentText(kept);
    referenced_->blockSignals(false);
}

void ForeignKeySheet::validate() {
    const bool ready = !splitNames(columns_->text()).isEmpty() && !table_->currentText().trimmed().isEmpty() &&
                       splitNames(referenced_->currentText()).size() == splitNames(columns_->text()).size();
    save_->setEnabled(ready);
}
