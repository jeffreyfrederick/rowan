#include "GeneralOptions.h"

#include <QSettings>

namespace {

constexpr auto kNewTabKey = "general/newTab";
constexpr auto kStackNamesKey = "general/stackNames";
constexpr auto kDelimiterKey = "csv/delimiter";
constexpr auto kQuoteKey = "csv/quote";
constexpr auto kLineBreakKey = "csv/lineBreak";
constexpr auto kDecimalKey = "csv/decimal";

}  // namespace

GeneralOptions& GeneralOptions::instance() {
    static GeneralOptions options;
    return options;
}

GeneralOptions::GeneralOptions() { reload(); }

void GeneralOptions::reload() {
    const QSettings s;
    newTab_ = s.value(kNewTabKey).toString() == u"empty" ? NewTab::Empty : NewTab::SqlEditor;
    stackNames_ = s.value(kStackNamesKey, false).toBool();  // a narrow strip of icons unless asked
    rowan::CsvStyle csv;
    const QString delimiter = s.value(kDelimiterKey).toString();
    if (delimiter.size() == 1 && delimiters().contains(delimiter.at(0))) csv.delimiter = delimiter.at(0);
    const QString quote = s.value(kQuoteKey).toString();
    csv.quote = quote == u"double"   ? rowan::CsvStyle::Quote::Double
                : quote == u"single" ? rowan::CsvStyle::Quote::Single
                : quote == u"never"  ? rowan::CsvStyle::Quote::Never
                                     : rowan::CsvStyle::Quote::IfNeeded;
    const QString lineBreak = s.value(kLineBreakKey).toString();
    if (lineBreaks().contains(lineBreak)) csv.lineBreak = lineBreak;
    csv.decimal = s.value(kDecimalKey).toString() == u"," ? u',' : u'.';
    csv_ = csv;
}

void GeneralOptions::setNewTab(NewTab opens) {
    if (opens == newTab_) return;
    newTab_ = opens;
    QSettings().setValue(kNewTabKey, opens == NewTab::Empty ? QStringLiteral("empty") : QStringLiteral("editor"));
    emit changed();
}

void GeneralOptions::setStackNames(bool on) {
    if (on == stackNames_) return;
    stackNames_ = on;
    QSettings().setValue(kStackNamesKey, on);
    emit changed();
}

void GeneralOptions::setCsv(const rowan::CsvStyle& style) {
    if (style == csv_) return;
    csv_ = style;
    QSettings s;
    s.setValue(kDelimiterKey, QString(style.delimiter));
    s.setValue(kQuoteKey, style.quote == rowan::CsvStyle::Quote::Double   ? QStringLiteral("double")
                          : style.quote == rowan::CsvStyle::Quote::Single ? QStringLiteral("single")
                          : style.quote == rowan::CsvStyle::Quote::Never  ? QStringLiteral("never")
                                                                          : QStringLiteral("ifNeeded"));
    s.setValue(kLineBreakKey, style.lineBreak);
    s.setValue(kDecimalKey, QString(style.decimal));
    // The export wizard starts from these again, not from what it last used.
    for (const char* key : {"export/delimiter", "export/quote", "export/lineBreak", "export/decimal"}) s.remove(QString::fromLatin1(key));
    emit changed();
}
