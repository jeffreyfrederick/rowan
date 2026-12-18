#pragma once

#include <QObject>
#include <QStringList>

// Customize Toolbar: which items the toolbar shows, in order. One list
// for every window, kept in QSettings; windows follow changed().
//
// The bar has a left group, the status pill in the middle and a right group. Items
// before Status go left and items after it go right. Without Status, the first
// Flexible Space divides them, and any others are plain spaces: each group is
// packed against its own edge.
class ToolbarLayout : public QObject {
    Q_OBJECT
public:
    static ToolbarLayout& instance();

    struct Item {
        QString id;
        QString title;
        QString icon;
        bool repeats = false;  // spaces and separators can be used more than once
    };
    // Every item, defaults first, then the extras.
    static QList<Item> catalog();
    static Item item(const QString& id);
    static QStringList defaults();

    QStringList items() const { return items_; }
    void setItems(const QStringList& items);
    void restoreDefaults();
    bool isDefault() const { return items_ == defaults(); }
    void reload();  // from QSettings, as a restart would

    // The items each side shows, with the divider taken out.
    static void split(const QStringList& items, QStringList* leading, QStringList* trailing);

signals:
    void changed();

private:
    ToolbarLayout();
    QStringList items_;
};
