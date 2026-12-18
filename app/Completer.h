#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>

#include <memory>

#include "Completion.h"

class QLabel;
class QListView;
class QStandardItemModel;
class SqlEditor;

// How autocomplete behaves, from Settings. Changes apply live.
class CompletionOptions : public QObject {
    Q_OBJECT
public:
    static CompletionOptions& instance();
    bool suggestWhileTyping() const { return suggestWhileTyping_; }
    void setSuggestWhileTyping(bool on);
    rowan::completion::KeywordCase keywordCase() const { return keywordCase_; }
    void setKeywordCase(rowan::completion::KeywordCase keywordCase);

private:
    CompletionOptions();
    bool suggestWhileTyping_ = true;
    rowan::completion::KeywordCase keywordCase_ = rowan::completion::KeywordCase::Upper;
};

// One connection's schema cache and name counts, shared by all its query tabs.
class CompletionSource : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    std::shared_ptr<const rowan::Catalog> catalog() const { return catalog_; }
    void setCatalog(std::shared_ptr<const rowan::Catalog> catalog) { catalog_ = std::move(catalog); }
    const QHash<QString, int>& usage() const { return usage_; }
    void setUsage(QHash<QString, int> usage) { usage_ = std::move(usage); }
    void noteStatement(const QString& sql);  // a statement ran; its names count
    void noteName(const QString& name) { ++usage_[name.toLower()]; }
    // Saved queries' keywords: typing one offers the query, which goes in whole.
    struct KeywordQuery {
        QString keyword;
        QString name;
        QString sql;
    };
    const QList<KeywordQuery>& keywordQueries() const { return keywordQueries_; }
    void setKeywordQueries(QList<KeywordQuery> queries) { keywordQueries_ = std::move(queries); }

private:
    QList<KeywordQuery> keywordQueries_;
    std::shared_ptr<const rowan::Catalog> catalog_;
    QHash<QString, int> usage_;
};

class CompletionPopup;
class SignatureHint;

// Autocomplete for one editor. Watches its keys, never takes its focus.
class Completer : public QObject {
    Q_OBJECT
public:
    Completer(SqlEditor* editor, CompletionSource* source);
    ~Completer() override;

    void open();  // Ctrl+Space: show whatever fits here, typed or not
    void offer();  // opened unasked, after * or a JOIN: only Tab accepts
    void close();
    bool isOpen() const;
    int count() const;
    QString labelAt(int row) const;
    QString detailAt(int row) const;
    int currentRow() const;
    void accept();
    QString hint() const;  // the signature hint's text, empty when hidden
    // This tab's search_path, after a run reads it; empty means the connection's.
    void setSearchPath(const QStringList& path) { searchPath_ = path; }
    const QStringList& searchPath() const { return searchPath_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void onTextChanged();
    rowan::completion::Context analyzeHere() const;
    void refresh(bool forced);
    void place();
    void updateHint();

    SqlEditor* editor_;
    QPointer<CompletionSource> source_;
    CompletionPopup* popup_;
    SignatureHint* hint_;
    QList<rowan::completion::Item> items_;
    rowan::completion::Context context_;
    QString typed_;         // the key just pressed, until the edit it makes lands
    bool forced_ = false;   // opened with Ctrl+Space: stays open with nothing typed
    bool offered_ = false;  // opened unasked; Enter stays a new line
    QStringList searchPath_;
};
