#pragma once

#include <QHash>
#include <QList>
#include <QString>

#include <optional>

#include "Types.h"

// Autocomplete without a parser: a tokenizer, a look at what comes before the
// cursor, and a ranking. Pure, so it tests without an editor or a server.
namespace rowan::completion {

enum class KeywordCase { Upper, Lower, AsTyped };

struct Token {
    enum class Kind { Word, Quoted, Dot, Comma, Open, Close, Semicolon, String, Comment, Other };
    Kind kind = Kind::Other;
    int start = 0;
    int end = 0;          // one past the last character
    bool closed = true;   // a string, quoted name or block comment that's been ended
    QString text;         // a quoted name without its quotes; otherwise as written
};

// Comments and strings (dollar-quoted too) come back as single tokens, so
// nothing inside them is mistaken for SQL.
QList<Token> tokenize(const QString& sql);

struct Context {
    enum class Want { Nothing, Keywords, Tables, SchemaMembers, Columns, Expression };
    Want want = Want::Keywords;
    QString prefix;        // the part of the name typed so far, quotes stripped
    bool quoted = false;   // the user opened a quote
    int replaceFrom = 0;   // the typed name's span in the text, quote included
    int replaceTo = 0;
    QString qualifier;     // the name before the dot
    std::optional<TableRef> table;  // for Columns: whose columns
    QString schema;                 // for SchemaMembers
    QList<TableRef> scope;          // tables the cursor's query level uses, in order
    QStringList scopeNames;         // what the query calls each one: its alias, or its name as written
    QHash<QString, TableRef> aliases;  // alias or table name, folded as Postgres folds it
    QList<CatalogTable> derived;    // CTEs first, then FROM subqueries, as tables with no schema
    int cteCount = 0;               // how many of derived are CTEs
    QStringList searchPath;         // where unqualified names resolve, in order
    bool afterDot = false;
    // JOIN suggestions: the scope entry a JOIN just named, and whether ON is typed yet.
    std::optional<int> joined;
    bool afterOn = false;
    bool statementStart = false;  // nothing before the cursor in this statement: snippets fit
    // Just after * in a select list: replaceFrom..replaceTo is the * (o.* included).
    bool star = false;
    QString starQualifier;        // o in o.*, as written; empty for a bare *
};

// What to offer at this cursor position in the whole editor text. An empty
// search path means the catalog's own.
Context analyze(const QString& text, int cursor, const Catalog& catalog, const QStringList& searchPath = {});

struct Item {
    enum class Kind { Keyword, Schema, Table, View, Column, Function, Join, Snippet, Expansion, SavedQuery };
    Kind kind = Kind::Keyword;
    QString label;
    QString detail;       // the type, schema or result, shown dimmed
    QString insert;       // what replaces the typed prefix
    int cursorBack = 0;   // where the cursor lands, counted back from the end of insert
    QList<int> matched;   // label positions the prefix matched, for highlighting
    int score = 0;
};

// Short triggers for whole statements: sel → SELECT * FROM. $0 marks where the
// cursor goes. Statement snippets fit at a statement's start, expression ones
// where a value goes.
struct Snippet {
    QString trigger;
    QString body;
    bool expression = false;
};
const QList<Snippet>& snippets();

// Ranked: prefix, then word starts (cid → customer_id), then fuzzy. Names in the
// statement and names history uses often rise. After a JOIN, the foreign keys
// between it and the tables before it come first, as ON conditions.
QList<Item> suggest(const Catalog& catalog, const Context& context, const QHash<QString, int>& usage,
                    KeywordCase keywordCase, int limit = 200);

// The call the cursor is inside, for the signature hint.
struct Call {
    QString function;
    int argument = 0;  // which one is being typed, from 0
};
std::optional<Call> callAt(const QString& text, int cursor);
QStringList signatures(const Catalog& catalog, const QString& function);

// Quotes a name when Postgres would need it: anything but a plain lower-case
// name, or a reserved keyword.
QString quoteIfNeeded(const QString& name, const Catalog& catalog);

// How often each name appears in these statements, lower case. Feeds the ranking.
QHash<QString, int> countNames(const QStringList& statements);

}  // namespace rowan::completion
