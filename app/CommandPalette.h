#pragma once

#include <functional>

#include "FloatingPanel.h"

class QListWidget;

namespace uikit {
class SearchField;
}

// Open Anything (Ctrl+P): a floating 560 px panel with fuzzy search over tables, actions and
// queries. Lives inside the window, so it never takes focus from another app.
class CommandPalette : public FloatingPanel {
    Q_OBJECT
public:
    struct Item {
        QString icon;
        QString title;
        QString detail;    // the schema, folder or when it ran
        QString shortcut;  // shown on the right
        std::function<void()> run;
        int group = 0;     // ties sort by group: lower comes first
        std::function<void()> runInNewTab;  // Ctrl+Enter, for what opens in a tab
    };

    explicit CommandPalette(QWidget* host);

    // listAll: with nothing typed, every item shows, not only the app's features.
    void open(const QList<Item>& items, bool listAll = false);
    void addItems(const QList<Item>& items);  // late arrivals, like history
    // What open was given, made again now that more has loaded (tables, databases);
    // what's typed and what's picked stay.
    void replaceItems(const QList<Item>& items);
    // Still loading: Enter with no match yet waits for what's coming, then opens it.
    void setLoading(bool loading);
    bool isWaiting() const { return waiting_; }
    void close() { hidePanel(); }

    uikit::SearchField* field() const { return field_; }
    QListWidget* list() const { return list_; }
    int resultCount() const;
    QString resultTitle(int row) const;
    void activate(int row, bool newTab = false);  // newTab: Ctrl+Enter

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void filter();
    void step(int delta);

    uikit::SearchField* field_;
    QListWidget* list_;
    QList<Item> items_;
    int given_ = 0;  // how many of items_ open or replaceItems gave; addItems' come after
    bool loading_ = false;
    bool listAll_ = false;
    bool waiting_ = false;  // Enter came before anything matched
    bool waitingNewTab_ = false;
};
