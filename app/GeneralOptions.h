#pragma once

#include <QObject>

#include "Types.h"

// Settings > General: what Ctrl+T opens, the database stack's
// names, and how CSV is written. Changes apply live and are kept in QSettings.
class GeneralOptions : public QObject {
    Q_OBJECT
public:
    static GeneralOptions& instance();

    enum class NewTab { SqlEditor, Empty };
    NewTab newTab() const { return newTab_; }
    void setNewTab(NewTab opens);

    // Names beside the stack's dots; off, the strip is the dots alone.
    bool stackNames() const { return stackNames_; }
    void setStackNames(bool on);

    // CSV File: for exported results, the export wizard's starting values and Copy as CSV.
    rowan::CsvStyle csv() const { return csv_; }
    void setCsv(const rowan::CsvStyle& style);
    static QList<QChar> delimiters() { return {u'\t', u',', u';'}; }
    static QStringList lineBreaks() { return {QStringLiteral("\n"), QStringLiteral("\r\n"), QStringLiteral("\r")}; }

    void reload();  // from QSettings, as a restart would

signals:
    void changed();

private:
    GeneralOptions();

    NewTab newTab_ = NewTab::SqlEditor;
    bool stackNames_ = false;
    rowan::CsvStyle csv_;
};
