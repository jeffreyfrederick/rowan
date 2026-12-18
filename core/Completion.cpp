#include "Completion.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>

#include "Fuzzy.h"
#include "SqlScript.h"

namespace rowan::completion {
namespace {

using Kind = Token::Kind;

// Ranking tiers: any prefix match beats any word-start match beats any fuzzy one.
constexpr int kPrefixTier = 3000;
constexpr int kWordStartTier = 2000;
constexpr int kFuzzyTier = 1000;
constexpr int kFuzzyCap = 900;      // keeps a fuzzy score inside its tier
constexpr int kExactBonus = 100;
constexpr int kJoinBoost = 600;     // a foreign key's ON condition beats any keyword
constexpr int kColumnBoost = 300;   // in an expression: the statement's columns first,
constexpr int kFunctionBoost = 150; // then functions, then keywords
constexpr int kPathBoost = 50;      // a table reachable without its schema
constexpr int kSnippetLag = 50;
constexpr int kUsageWeight = 4;
constexpr int kUsageCap = 50;
constexpr int kMaxSignatures = 5;


// Clause words that start an expression: after them come columns and functions.
const QSet<QString>& expressionWords() {
    static const QSet<QString> words = {"SELECT", "WHERE", "ON", "BY", "HAVING", "SET", "AND", "OR", "NOT", "RETURNING",
                                        "WHEN", "THEN", "ELSE", "CASE", "DISTINCT", "IN", "IS", "LIKE", "ILIKE",
                                        "BETWEEN", "VALUES", "USING"};
    return words;
}

const QSet<QString>& tableWords() {
    static const QSet<QString> words = {"FROM", "JOIN", "UPDATE", "INTO", "TABLE", "TRUNCATE"};
    return words;
}

// Words that end a FROM item, so they're never read as its alias.
const QSet<QString>& aliasStops() {
    static const QSet<QString> words = {"WHERE", "JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS", "NATURAL",
                                        "ON", "USING", "GROUP", "ORDER", "HAVING", "LIMIT", "OFFSET", "FETCH", "UNION",
                                        "INTERSECT", "EXCEPT", "WINDOW", "SET", "VALUES", "RETURNING", "FOR", "LATERAL",
                                        "TABLESAMPLE", "DEFAULT", "SELECT", "ONLY", "AS"};
    return words;
}

// Where a select list ends.
const QSet<QString>& selectListEnds() {
    static const QSet<QString> words = {"FROM", "INTO", "WHERE", "GROUP", "HAVING", "ORDER", "LIMIT", "OFFSET",
                                        "UNION", "INTERSECT", "EXCEPT", "WINDOW", "FETCH", "FOR"};
    return words;
}

// Words a parenthesis can follow without being a call.
const QSet<QString>& notCalls() {
    static const QSet<QString> words = {"AS", "EXISTS", "OVER", "FILTER", "WITHIN", "ANY", "ALL", "SOME", "ARRAY", "ROW"};
    return words;
}

bool isName(const Token& t) { return t.kind == Kind::Word || t.kind == Kind::Quoted; }
QString upper(const Token& t) { return t.kind == Kind::Word ? t.text.toUpper() : QString(); }

// Postgres folds an unquoted name to lower case; a quoted one is taken as written.
QString folded(const Token& t) { return t.kind == Kind::Quoted ? t.text : t.text.toLower(); }
bool sameName(const QString& stored, const Token& t) { return stored == folded(t); }

QString quoted(const QString& name) {
    QString out = name;
    out.replace(u'"', QStringLiteral("\"\""));
    return u'"' + out + u'"';
}

// As typed follows the first letter: sel → select, Sel or SEL → SELECT.
QString keywordText(const QString& word, KeywordCase keywordCase, const QString& typed) {
    switch (keywordCase) {
    case KeywordCase::Upper: return word.toUpper();
    case KeywordCase::Lower: return word.toLower();
    case KeywordCase::AsTyped: return !typed.isEmpty() && typed[0].isLower() ? word.toLower() : word.toUpper();
    }
    return word;
}

// cid → customer_id: each typed run is the start of the next word.
bool matchWordStarts(const QString& pattern, const QString& label, QList<int>* positions) {
    QList<int> starts;
    for (int i = 0; i < label.size(); ++i) {
        const bool start = i == 0 || !label[i - 1].isLetterOrNumber() ||
                           (label[i - 1].isLower() && label[i].isUpper()) ||
                           (label[i - 1].isLetter() && label[i].isDigit());
        if (start && label[i].isLetterOrNumber()) starts.append(i);
    }
    const QString lower = label.toLower();
    const std::function<bool(int, int)> from = [&](int p, int word) -> bool {
        if (p == pattern.size()) return true;
        for (int w = word; w < starts.size(); ++w) {
            const int at = starts[w];
            for (int k = int(pattern.size()) - p; k >= 1; --k) {
                if (at + k > lower.size() || lower.mid(at, k) != pattern.mid(p, k)) continue;
                const int mark = int(positions->size());
                for (int c = 0; c < k; ++c) positions->append(at + c);
                if (from(p + k, w + 1)) return true;
                positions->resize(mark);
            }
        }
        return false;
    };
    return from(0, 0);
}

const CatalogTable* tableIn(const Catalog& catalog, const QList<CatalogTable>& derived, const TableRef& ref) {
    const QList<CatalogTable>& list = ref.schema.isEmpty() ? derived : catalog.tables;
    for (const CatalogTable& table : list)
        if (table.ref == ref) return &table;
    return nullptr;
}

// One statement's tokens and what its names refer to. Query levels are read
// separately, so a CTE's tables never leak into the query that uses it.
class Resolver {
public:
    struct Level {
        QList<TableRef> scope;
        QStringList names;  // alias, or the name as written
        QHash<QString, TableRef> aliases;
        QList<std::pair<int, int>> joins;  // scope index, the item's last token
    };

    Resolver(const QString& text, const QList<Token>& tokens, const Catalog& catalog, const QStringList& path,
             QList<CatalogTable>* derived)
        : text_(text), t_(tokens), catalog_(catalog), path_(path), derived_(derived), pairs_(tokens.size(), -1) {
        QList<int> open;
        for (int i = 0; i < t_.size(); ++i) {
            if (t_[i].kind == Kind::Open) open.append(i);
            else if (t_[i].kind == Kind::Close && !open.isEmpty()) pairs_[open.takeLast()] = i;
        }
    }

    int size() const { return int(t_.size()); }
    const Token& at(int i) const { return t_[i]; }
    int closeOf(int open) const { return pairs_[open] < 0 ? size() : pairs_[open]; }

    std::optional<TableRef> findTable(const Token* schema, const Token& name) const {
        if (schema) {
            for (const CatalogTable& table : catalog_.tables)
                if (sameName(table.ref.schema, *schema) && sameName(table.ref.name, name)) return table.ref;
            return std::nullopt;
        }
        for (const CatalogTable& table : *derived_)
            if (sameName(table.ref.name, name)) return table.ref;
        for (const QString& schemaName : path_)  // first on the search path wins, as on the server
            for (const CatalogTable& table : catalog_.tables)
                if (table.ref.schema == schemaName && sameName(table.ref.name, name)) return table.ref;
        // Off the path: the server wouldn't find it, but the user clearly means it.
        for (const CatalogTable& table : catalog_.tables)
            if (sameName(table.ref.name, name)) return table.ref;
        return std::nullopt;
    }

    // FROM orders o, JOIN customers AS c, FROM (SELECT …) s, UPDATE x, INTO y,
    // at this level only: nested parentheses are other levels.
    Level scanLevel(int from, int to) {
        Level level;
        for (int i = from; i < to; ++i) {
            // A closed group is another level; an unclosed one is still being typed.
            if (t_[i].kind == Kind::Open && pairs_[i] >= 0) {
                i = pairs_[i];
                continue;
            }
            const QString word = upper(t_[i]);
            if (!tableWords().contains(word)) continue;
            int j = i + 1;
            while (j < to) {
                if (upper(t_[j]) == u"ONLY") ++j;
                if (j >= to) break;
                std::optional<TableRef> table;
                QString written;
                int subquery = -1;
                if (t_[j].kind == Kind::Open) {
                    subquery = j;
                    j = closeOf(j) + 1;
                } else if (isName(t_[j]) && !aliasStops().contains(upper(t_[j]))) {
                    const int first = j;
                    const Token* schema = nullptr;
                    const Token* name = &t_[j];
                    if (j + 2 < to && t_[j + 1].kind == Kind::Dot && isName(t_[j + 2])) {
                        schema = &t_[j];
                        name = &t_[j + 2];
                        j += 2;
                    }
                    written = text_.mid(t_[first].start, t_[j].end - t_[first].start);
                    ++j;
                    table = findTable(schema, *name);
                } else {
                    break;
                }
                if (j < to && upper(t_[j]) == u"AS") ++j;
                QString alias;
                if (j < to && isName(t_[j]) && !aliasStops().contains(upper(t_[j])) &&
                    !(t_[j].kind == Kind::Word && catalog_.reserved.contains(t_[j].text.toLower()))) {
                    alias = folded(t_[j]);
                    written = text_.mid(t_[j].start, t_[j].end - t_[j].start);
                    ++j;
                }
                if (subquery >= 0 && !alias.isEmpty()) {  // a subquery is a table named by its alias
                    derived_->append({{QString(), alias}, TableInfo::Kind::View, selectColumns(subquery + 1, closeOf(subquery))});
                    table = derived_->last().ref;
                }
                if (table) {
                    level.scope.append(*table);
                    level.names.append(written);
                    if (!table->schema.isEmpty()) level.aliases.insert(table->name, *table);
                    if (!alias.isEmpty()) level.aliases.insert(alias, *table);
                    if (word == u"JOIN") level.joins.append({int(level.scope.size()) - 1, j - 1});
                }
                // Only a FROM list goes on after a comma.
                if (word == u"FROM" && j < to && t_[j].kind == Kind::Comma) {
                    ++j;
                    continue;
                }
                break;
            }
            i = j - 1;
        }
        return level;
    }

    // A query's output columns: named by AS or a bare alias, or by the column or
    // function they come from, the way Postgres names them. * brings its table's.
    QList<CatalogColumn> selectColumns(int from, int to) {
        QList<CatalogColumn> out;
        int i = from;
        while (i < to && upper(t_[i]) != u"SELECT") i = t_[i].kind == Kind::Open ? closeOf(i) + 1 : i + 1;
        if (i >= to) return out;
        ++i;
        if (i < to && upper(t_[i]) == u"DISTINCT") {
            ++i;
            if (i + 1 < to && upper(t_[i]) == u"ON" && t_[i + 1].kind == Kind::Open) i = closeOf(i + 1) + 1;
        }
        int end = i;
        while (end < to && !selectListEnds().contains(upper(t_[end])))
            end = t_[end].kind == Kind::Open ? closeOf(end) + 1 : end + 1;
        end = qMin(end, to);
        const Level inner = scanLevel(from, to);

        const auto typeOf = [&](int a, int b) -> QString {
            if (b - a == 1 && isName(t_[a])) {
                for (const TableRef& ref : inner.scope)
                    if (const CatalogTable* table = tableIn(catalog_, *derived_, ref))
                        for (const CatalogColumn& column : table->columns)
                            if (sameName(column.name, t_[a])) return column.type;
            } else if (b - a == 3 && isName(t_[a]) && t_[a + 1].kind == Kind::Dot && isName(t_[a + 2])) {
                if (const auto ref = inner.aliases.value(folded(t_[a])); !ref.name.isEmpty())
                    if (const CatalogTable* table = tableIn(catalog_, *derived_, ref))
                        for (const CatalogColumn& column : table->columns)
                            if (sameName(column.name, t_[a + 2])) return column.type;
            }
            return {};
        };
        const auto addAll = [&](const TableRef& ref) {
            if (const CatalogTable* table = tableIn(catalog_, *derived_, ref)) out += table->columns;
        };

        int a = i;
        for (int k = i; k <= end; ++k) {
            const bool split = k == end || t_[k].kind == Kind::Comma;
            if (k < end && t_[k].kind == Kind::Open) {
                k = closeOf(k);
                continue;
            }
            if (!split) continue;
            const int b = k;
            const int n = b - a;
            if (n == 1 && t_[a].text == u"*") {
                for (const TableRef& ref : inner.scope) addAll(ref);
            } else if (n == 3 && isName(t_[a]) && t_[a + 1].kind == Kind::Dot && t_[a + 2].text == u"*") {
                addAll(inner.aliases.value(folded(t_[a])));
            } else if (n >= 2 && isName(t_[b - 1]) && upper(t_[b - 2]) == u"AS") {
                out.append({folded(t_[b - 1]), typeOf(a, b - 2)});
            } else if (n >= 2 && isName(t_[b - 1]) && t_[b - 2].kind != Kind::Dot &&
                       (t_[b - 2].kind == Kind::Close || isName(t_[b - 2])) &&
                       !(t_[b - 1].kind == Kind::Word && catalog_.reserved.contains(t_[b - 1].text.toLower()))) {
                out.append({folded(t_[b - 1]), typeOf(a, b - 1)});  // count(*) n
            } else if (n == 1 && isName(t_[a])) {
                out.append({folded(t_[a]), typeOf(a, b)});
            } else if (n == 3 && isName(t_[a]) && t_[a + 1].kind == Kind::Dot && isName(t_[a + 2])) {
                out.append({folded(t_[a + 2]), typeOf(a, b)});
            } else if (n >= 2 && isName(t_[a]) && t_[a + 1].kind == Kind::Other && t_[a + 1].text == u":") {
                out.append({folded(t_[a]), QString()});  // id::text is still id
            } else if (n >= 3 && isName(t_[a]) && t_[a + 1].kind == Kind::Open && closeOf(a + 1) == b - 1) {
                out.append({t_[a].text.toLower(), QString()});  // count(*) is count
            }
            a = k + 1;
        }
        return out;
    }

private:
    const QString& text_;
    const QList<Token>& t_;
    const Catalog& catalog_;
    const QStringList& path_;
    QList<CatalogTable>* derived_;
    QList<int> pairs_;
};

}  // namespace

const QList<Snippet>& snippets() {
    static const QList<Snippet> list = {
        {"sel", "SELECT * FROM $0"},
        {"selc", "SELECT count(*) FROM $0"},
        {"selw", "SELECT * FROM $0 WHERE "},
        {"ins", "INSERT INTO $0 () VALUES ()"},
        {"upd", "UPDATE $0 SET  WHERE "},
        {"del", "DELETE FROM $0 WHERE "},
        {"cte", "WITH $0 AS (\n    SELECT \n)\nSELECT * FROM "},
        {"case", "CASE WHEN $0 THEN  ELSE  END", true},
    };
    return list;
}

QList<Token> tokenize(const QString& s) {
    QList<Token> out;
    const int n = int(s.size());
    int i = 0;
    const auto add = [&](Kind kind, int start, int end, bool closed = true, QString text = {}) {
        Token t;
        t.kind = kind;
        t.start = start;
        t.end = end;
        t.closed = closed;
        t.text = text.isNull() ? s.mid(start, end - start) : text;
        out.append(t);
    };
    static const QRegularExpression dollarTag(QStringLiteral(R"(\G\$([A-Za-z_][A-Za-z0-9_]*)?\$)"));
    while (i < n) {
        const QChar c = s[i];
        // Comments and strings as the server reads them: nested block comments, E''
        // escapes, prefixed literals. Plain quoted names are read below, for their text.
        const sqlscript::Lex lex = c.isSpace() || c == u'"' ? sqlscript::Lex{sqlscript::Lexeme::None, i, true} : sqlscript::lexAt(s, i);
        if (c.isSpace()) {
            ++i;
        } else if (lex.kind == sqlscript::Lexeme::LineComment) {
            add(Kind::Comment, i, lex.end, false);  // the cursor at the line's end is still inside
            i = lex.end;
        } else if (lex.kind == sqlscript::Lexeme::BlockComment) {
            add(Kind::Comment, i, lex.end, lex.closed);
            i = lex.end;
        } else if (lex.kind == sqlscript::Lexeme::QuotedName) {  // U&"…": a name, but not one to complete
            add(Kind::Other, i, lex.end, lex.closed);
            i = lex.end;
        } else if (lex.kind != sqlscript::Lexeme::None) {
            add(Kind::String, i, lex.end, lex.closed);
            i = lex.end;
        } else if (c == u'"') {
            int j = i + 1;
            bool closed = false;
            QString text;
            while (j < n) {
                if (s[j] == c) {
                    if (j + 1 < n && s[j + 1] == c) {  // doubled: an escaped quote
                        text += c;
                        j += 2;
                        continue;
                    }
                    closed = true;
                    ++j;
                    break;
                }
                text += s[j++];
            }
            add(c == u'"' ? Kind::Quoted : Kind::String, i, j, closed, c == u'"' ? text : QString());
            i = j;
        } else if (c == u'$') {
            const QRegularExpressionMatch tag = dollarTag.match(s, i);
            if (tag.hasMatch()) {
                const int body = int(tag.capturedEnd());
                const int close = int(s.indexOf(tag.captured(0), body));
                const int end = close < 0 ? n : close + int(tag.capturedLength());
                add(Kind::String, i, end, close >= 0);
                i = end;
            } else {  // $1, a parameter
                int j = i + 1;
                while (j < n && s[j].isDigit()) ++j;
                add(Kind::Other, i, j);
                i = j;
            }
        } else if (c.isLetter() || c == u'_') {
            int j = i + 1;
            while (j < n && sqlscript::isNameChar(s[j])) ++j;
            add(Kind::Word, i, j);
            i = j;
        } else if (c.isDigit()) {
            int j = i + 1;
            while (j < n && (s[j].isDigit() || s[j] == u'.' || s[j] == u'e' || s[j] == u'E')) ++j;
            add(Kind::Other, i, j);
            i = j;
        } else {
            const Kind kind = c == u'.' ? Kind::Dot : c == u',' ? Kind::Comma : c == u'(' ? Kind::Open
                            : c == u')' ? Kind::Close : c == u';' ? Kind::Semicolon : Kind::Other;
            add(kind, i, i + 1);
            ++i;
        }
    }
    return out;
}

Context analyze(const QString& text, int cursor, const Catalog& catalog, const QStringList& searchPath) {
    Context ctx;
    ctx.replaceFrom = ctx.replaceTo = cursor;
    ctx.searchPath = !searchPath.isEmpty()         ? searchPath
                     : !catalog.searchPath.isEmpty() ? catalog.searchPath
                                                     : QStringList{QStringLiteral("pg_catalog"), QStringLiteral("public")};
    QList<Token> all = tokenize(text);
    // A quote just opened pairs with the next one in the text and garbles the rest;
    // read what's before the cursor and what's after it apart instead.
    for (const Token& t : all) {
        if (t.kind != Kind::Quoted || t.start >= cursor || cursor >= t.end) continue;
        all = tokenize(text.left(cursor));
        for (Token rest : tokenize(text.mid(cursor))) {
            rest.start += cursor;
            rest.end += cursor;
            all.append(rest);
        }
        break;
    }

    // The statement around the cursor: between the semicolons on either side.
    qsizetype first = 0;
    qsizetype last = all.size();
    for (qsizetype i = 0; i < all.size(); ++i) {
        if (all[i].kind != Kind::Semicolon) continue;
        if (all[i].end <= cursor) {
            first = i + 1;
        } else {
            last = i;
            break;
        }
    }
    const QList<Token> st = all.mid(first, last - first);

    int lastBefore = -1;  // the last whole token before the cursor, not counting the one being typed
    for (int i = 0; i < st.size(); ++i) {
        const Token& t = st[i];
        const bool inside = cursor > t.start && (cursor < t.end || (!t.closed && cursor <= t.end));
        if ((t.kind == Kind::String || t.kind == Kind::Comment) && inside) {
            ctx.want = Context::Want::Nothing;
            return ctx;
        }
        // The name being typed: a word the cursor is in or just after, or an open quote.
        const bool typing = (t.kind == Kind::Word && t.start < cursor && cursor <= t.end) ||
                            (t.kind == Kind::Quoted && inside && !(t.closed && cursor == t.end));
        if (typing) {
            ctx.quoted = t.kind == Kind::Quoted;
            ctx.replaceFrom = t.start;
            ctx.replaceTo = t.end;
            ctx.prefix = ctx.quoted ? text.mid(t.start + 1, cursor - t.start - 1).replace(QStringLiteral("\"\""), QStringLiteral("\""))
                                    : text.mid(t.start, cursor - t.start);
            continue;
        }
        if (t.end <= cursor) lastBefore = i;
    }

    Resolver r(text, st, catalog, ctx.searchPath, &ctx.derived);

    // WITH a AS (…), b (x, y) AS (…): each a table with the columns its query makes.
    int mainStart = 0;
    if (!st.isEmpty() && upper(st[0]) == u"WITH") {
        int i = 1;
        if (i < r.size() && upper(st[i]) == u"RECURSIVE") ++i;
        while (i < r.size() && isName(st[i])) {
            const QString name = folded(st[i++]);
            QList<CatalogColumn> named;
            if (i < r.size() && st[i].kind == Token::Kind::Open) {
                for (int k = i + 1; k < r.closeOf(i); ++k)
                    if (isName(st[k])) named.append({folded(st[k]), QString()});
                i = r.closeOf(i) + 1;
            }
            if (i >= r.size() || upper(st[i]) != u"AS") break;
            ++i;
            if (i < r.size() && upper(st[i]) == u"NOT") ++i;
            if (i < r.size() && upper(st[i]) == u"MATERIALIZED") ++i;
            if (i >= r.size() || st[i].kind != Token::Kind::Open) break;
            const int close = r.closeOf(i);
            ctx.derived.append({{QString(), name}, TableInfo::Kind::View,
                                named.isEmpty() ? r.selectColumns(i + 1, close) : named});
            ctx.cteCount = int(ctx.derived.size());
            i = close + 1;
            if (i < r.size() && st[i].kind == Token::Kind::Comma) {
                ++i;
                continue;
            }
            break;
        }
        mainStart = i;
    }

    // The query levels around the cursor, outermost first. Aliases from all of
    // them count (a subquery can name the outer query's tables); the columns
    // offered come from the innermost.
    QList<int> enclosing;
    for (int i = 0; i < st.size() && st[i].start < cursor; ++i) {
        if (st[i].kind == Token::Kind::Open) enclosing.append(i);
        else if (st[i].kind == Token::Kind::Close && !enclosing.isEmpty()) enclosing.removeLast();
    }
    Resolver::Level innermost = r.scanLevel(mainStart, r.size());
    QHash<QString, TableRef> aliases = innermost.aliases;
    for (int open : enclosing) {
        const QString firstWord = open + 1 < r.size() ? upper(st[open + 1]) : QString();
        if (firstWord != u"SELECT" && firstWord != u"WITH" && firstWord != u"VALUES") continue;  // a call, not a query
        Resolver::Level level = r.scanLevel(open + 1, r.closeOf(open));
        for (auto it = level.aliases.begin(); it != level.aliases.end(); ++it) aliases.insert(it.key(), it.value());
        innermost = level;
    }
    ctx.scope = innermost.scope;
    ctx.scopeNames = innermost.names;
    ctx.aliases = aliases;

    // Right after JOIN t [alias], or after its ON: a foreign key can finish the line.
    for (const auto& [scopeIndex, itemEnd] : innermost.joins) {
        if (itemEnd == lastBefore) {
            ctx.joined = scopeIndex;
        } else if (lastBefore > 0 && upper(st[lastBefore]) == u"ON" && lastBefore - 1 == itemEnd) {
            ctx.joined = scopeIndex;
            ctx.afterOn = true;
        }
    }

    if (lastBefore < 0) {
        ctx.want = Context::Want::Keywords;
        ctx.statementStart = true;
        return ctx;
    }
    const Token& previous = st[lastBefore];

    // SELECT *| or SELECT o.*|: the * can become the columns it stands for.
    if (previous.text == u"*" && previous.end == cursor && ctx.prefix.isEmpty()) {
        int start = lastBefore;
        if (lastBefore >= 2 && st[lastBefore - 1].kind == Kind::Dot && isName(st[lastBefore - 2])) {
            ctx.starQualifier = text.mid(st[lastBefore - 2].start, st[lastBefore - 2].end - st[lastBefore - 2].start);
            start = lastBefore - 2;
        }
        // In a select list: right after SELECT or DISTINCT, or after a comma whose
        // clause is SELECT. Inside parentheses, as in count(*), it stays a *.
        bool selectList = false;
        const int before = start - 1;
        if (before >= 0 && (upper(st[before]) == u"SELECT" || upper(st[before]) == u"DISTINCT")) {
            selectList = true;
        } else if (before >= 0 && st[before].kind == Kind::Comma) {
            int depth = 0;
            for (int i = before - 1; i >= 0; --i) {
                if (st[i].kind == Kind::Close) {
                    ++depth;
                } else if (st[i].kind == Kind::Open) {
                    if (depth-- == 0) break;
                } else if (depth == 0 && (tableWords().contains(upper(st[i])) || expressionWords().contains(upper(st[i])))) {
                    selectList = upper(st[i]) == u"SELECT";
                    break;
                }
            }
        }
        if (selectList) {
            ctx.star = true;
            ctx.replaceFrom = st[start].start;
            ctx.replaceTo = cursor;
            ctx.want = Context::Want::Nothing;
            return ctx;
        }
        ctx.starQualifier.clear();
    }

    if (previous.kind == Kind::Dot) {
        ctx.afterDot = true;
        if (lastBefore < 1 || !isName(st[lastBefore - 1])) {
            ctx.want = Context::Want::Nothing;
            return ctx;
        }
        const Token& qualifier = st[lastBefore - 1];
        ctx.qualifier = qualifier.text;
        for (const QString& schema : catalog.schemas) {
            if (sameName(schema, qualifier)) {
                ctx.want = Context::Want::SchemaMembers;
                ctx.schema = schema;
                return ctx;
            }
        }
        if (ctx.aliases.contains(folded(qualifier))) ctx.table = ctx.aliases.value(folded(qualifier));
        else ctx.table = r.findTable(nullptr, qualifier);
        ctx.want = ctx.table ? Context::Want::Columns : Context::Want::Nothing;
        return ctx;
    }

    const QString word = upper(previous);
    if (tableWords().contains(word)) {
        ctx.want = Context::Want::Tables;
        return ctx;
    }

    // The clause the cursor is in: the nearest clause word back at this paren level.
    QString clause;
    bool inParentheses = false;
    int depth = 0;
    for (int i = lastBefore; i >= 0; --i) {
        const Token& t = st[i];
        if (t.kind == Kind::Close) ++depth;
        else if (t.kind == Kind::Open && depth > 0) --depth;
        else if (t.kind == Kind::Open) {  // inside parentheses: what's in them counts
            inParentheses = true;
            break;
        }
        else if (depth == 0 && (tableWords().contains(upper(t)) || expressionWords().contains(upper(t)))) {
            clause = upper(t);
            break;
        }
    }

    if (previous.kind == Kind::Comma) {
        // A call's arguments, a column list, VALUES: whatever's in parentheses is an expression.
        ctx.want = inParentheses     ? Context::Want::Expression
                 : clause == u"FROM" ? Context::Want::Tables
                 : clause.isEmpty() || tableWords().contains(clause) ? Context::Want::Keywords
                                                                     : Context::Want::Expression;
        return ctx;
    }
    if (previous.kind == Kind::Open || previous.kind == Kind::Other || expressionWords().contains(word)) {
        ctx.want = Context::Want::Expression;
        return ctx;
    }
    // Right after a name or a closing parenthesis: what usually follows is a keyword.
    ctx.want = Context::Want::Keywords;
    return ctx;
}

QList<Item> suggest(const Catalog& catalog, const Context& context, const QHash<QString, int>& usage,
                    KeywordCase keywordCase, int limit) {
    QList<Item> candidates;
    const auto onPath = [&](const QString& schema) { return context.searchPath.contains(schema); };
    const auto addKeywords = [&] {
        for (const QString& word : catalog.keywords) {
            const QString text = keywordText(word, keywordCase, context.prefix);
            candidates.append({Item::Kind::Keyword, text, {}, text});
        }
    };
    // Off the search path, a table only works with its schema in front.
    const auto addTable = [&](const CatalogTable& table, bool bare) {
        const bool view = table.kind != TableInfo::Kind::Table && table.kind != TableInfo::Kind::Foreign;
        const QString name = quoteIfNeeded(table.ref.name, catalog);
        candidates.append({view ? Item::Kind::View : Item::Kind::Table, table.ref.name, table.ref.schema,
                           bare || onPath(table.ref.schema) ? name : quoteIfNeeded(table.ref.schema, catalog) + u'.' + name});
    };
    const auto addColumns = [&](const CatalogTable& table, const QString& from) {
        for (const CatalogColumn& column : table.columns) {
            const QString detail = from.isEmpty() || column.type.isEmpty() ? column.type + from
                                                                           : column.type + QStringLiteral(" · ") + from;
            candidates.append({Item::Kind::Column, column.name, detail, quoteIfNeeded(column.name, catalog)});
        }
    };
    const auto addFunctions = [&](const QString& schema) {
        // Overloads share one entry; the hint shows them all. The cursor goes
        // inside the parentheses unless no overload takes anything.
        QHash<QString, bool> takesArguments;
        for (const CatalogFunction& function : catalog.functions)
            takesArguments[function.name] |= !function.arguments.isEmpty();
        QSet<QString> seen;
        for (const CatalogFunction& function : catalog.functions) {
            if (!schema.isEmpty() && function.schema != schema) continue;
            if (seen.contains(function.name)) continue;
            seen.insert(function.name);
            const QString name = quoteIfNeeded(function.name, catalog);
            const bool bare = !schema.isEmpty() || onPath(function.schema);
            candidates.append({Item::Kind::Function, function.name, function.result,
                               (bare ? name : quoteIfNeeded(function.schema, catalog) + u'.' + name) + QStringLiteral("()"),
                               takesArguments.value(function.name) ? 1 : 0});
        }
    };
    // The foreign keys between the table a JOIN just named and the ones before it.
    const auto addJoins = [&] {
        if (!context.joined) return;
        const int joined = *context.joined;
        const TableRef& target = context.scope.value(joined);
        const QString targetName = context.scopeNames.value(joined);
        const QString on = keywordText(QStringLiteral("on"), keywordCase, context.prefix);
        for (int p = 0; p < joined; ++p) {
            const TableRef& partner = context.scope[p];
            for (const CatalogForeignKey& key : catalog.foreignKeys) {
                const bool outgoing = key.from == partner && key.to == target;
                const bool incoming = key.from == target && key.to == partner;
                if (!outgoing && !incoming) continue;
                const QString fromName = outgoing ? context.scopeNames[p] : targetName;
                const QString toName = outgoing ? targetName : context.scopeNames[p];
                QStringList terms;
                for (int c = 0; c < key.fromColumns.size() && c < key.toColumns.size(); ++c)
                    terms.append(QStringLiteral("%1.%2 = %3.%4").arg(fromName, quoteIfNeeded(key.fromColumns[c], catalog),
                                                                    toName, quoteIfNeeded(key.toColumns[c], catalog)));
                const QString condition = terms.join(QStringLiteral(" AND "));
                const QString label = context.afterOn ? condition : on + u' ' + condition;
                candidates.append({Item::Kind::Join, label, key.name, label});
            }
        }
    };

    const auto addSnippets = [&](bool expression) {
        for (const Snippet& snippet : snippets()) {
            if (snippet.expression != expression) continue;
            QString body = keywordCase == KeywordCase::Lower || (keywordCase == KeywordCase::AsTyped && !context.prefix.isEmpty() &&
                                                                 context.prefix[0].isLower())
                               ? snippet.body.toLower()
                               : snippet.body;
            const int at = int(body.indexOf(QStringLiteral("$0")));
            body.remove(at, 2);
            QString preview = body.simplified();
            candidates.append({Item::Kind::Snippet, snippet.trigger, preview, body, int(body.size()) - at});
        }
    };

    // SELECT *: one suggestion, the columns themselves.
    if (context.star) {
        QStringList columns;
        if (!context.starQualifier.isEmpty()) {
            const QString key = context.starQualifier.startsWith(u'"') ? context.starQualifier.mid(1, context.starQualifier.size() - 2)
                                                                       : context.starQualifier.toLower();
            if (const CatalogTable* table = tableIn(catalog, context.derived, context.aliases.value(key)))
                for (const CatalogColumn& column : table->columns)
                    columns.append(context.starQualifier + u'.' + quoteIfNeeded(column.name, catalog));
        } else {
            QList<int> tables;  // each table once, in the order the query names them
            for (int i = 0; i < context.scope.size(); ++i) {
                bool seen = false;
                for (int k : tables) seen |= context.scope[k] == context.scope[i];
                if (!seen) tables.append(i);
            }
            for (int i : tables)
                if (const CatalogTable* table = tableIn(catalog, context.derived, context.scope[i]))
                    for (const CatalogColumn& column : table->columns)
                        columns.append((tables.size() > 1 ? context.scopeNames[i] + u'.' : QString()) +
                                       quoteIfNeeded(column.name, catalog));
        }
        if (columns.isEmpty()) return {};
        const QString list = columns.join(QStringLiteral(", "));
        const QString count = columns.size() == 1 ? QStringLiteral("1 column") : QStringLiteral("%1 columns").arg(columns.size());
        return {{Item::Kind::Expansion, list, count, list}};
    }

    switch (context.want) {
    case Context::Want::Nothing:
        return {};
    case Context::Want::Keywords:
        addJoins();
        if (context.statementStart) addSnippets(false);
        addKeywords();
        break;
    case Context::Want::Tables:
        for (int i = 0; i < context.cteCount; ++i)
            candidates.append({Item::Kind::Table, context.derived[i].ref.name, QStringLiteral("WITH"),
                               quoteIfNeeded(context.derived[i].ref.name, catalog)});
        for (const CatalogTable& table : catalog.tables) addTable(table, false);
        for (const QString& schema : catalog.schemas)
            candidates.append({Item::Kind::Schema, schema, {}, quoteIfNeeded(schema, catalog)});
        break;
    case Context::Want::SchemaMembers:
        for (const CatalogTable& table : catalog.tables)
            if (table.ref.schema == context.schema) addTable(table, true);
        addFunctions(context.schema);
        break;
    case Context::Want::Columns:
        if (const CatalogTable* table = context.table ? tableIn(catalog, context.derived, *context.table) : nullptr)
            addColumns(*table, {});
        break;
    case Context::Want::Expression: {
        if (context.afterOn) addJoins();
        QList<TableRef> seen;
        for (const TableRef& ref : context.scope)
            if (!seen.contains(ref)) seen.append(ref);
        for (const TableRef& ref : seen)
            if (const CatalogTable* table = tableIn(catalog, context.derived, ref))
                addColumns(*table, seen.size() > 1 ? ref.name : QString());
        addFunctions({});
        addSnippets(true);
        addKeywords();
        break;
    }
    }

    const QString pattern = context.prefix.toLower();
    QList<Item> out;
    out.reserve(candidates.size());
    for (Item& item : candidates) {
        const QString label = item.label.toLower();
        int score = 0;
        if (pattern.isEmpty()) {
            score = kPrefixTier;
        } else if (label.startsWith(pattern)) {
            score = kPrefixTier + (label == pattern ? kExactBonus : 0);
            for (int i = 0; i < pattern.size(); ++i) item.matched.append(i);
        } else if (QList<int> positions; matchWordStarts(pattern, item.label, &positions)) {
            score = kWordStartTier;
            item.matched = positions;
        } else if (const auto fuzzy = fuzzyMatch(pattern, item.label)) {
            score = kFuzzyTier + qBound(0, fuzzy->score, kFuzzyCap);
            item.matched = fuzzy->positions;
        } else {
            continue;
        }
        if (item.kind == Item::Kind::Join) score += kJoinBoost;
        // A snippet leads only when its trigger is typed exactly; otherwise keywords go first.
        if (item.kind == Item::Kind::Snippet && label != pattern) score -= kSnippetLag;
        if (context.want == Context::Want::Expression)
            score += item.kind == Item::Kind::Column ? kColumnBoost : item.kind == Item::Kind::Function ? kFunctionBoost : 0;
        if ((item.kind == Item::Kind::Table || item.kind == Item::Kind::View) && !item.insert.contains(u'.'))
            score += kPathBoost;
        score += qMin(usage.value(label), kUsageCap) * kUsageWeight;
        item.score = score;
        out.append(std::move(item));
    }
    // Nothing typed: the catalog's own order, so columns read as the table defines them.
    // Typed: on a tie, the shorter name is the closer match.
    const bool typed = !pattern.isEmpty();
    std::stable_sort(out.begin(), out.end(), [typed](const Item& a, const Item& b) {
        if (a.score != b.score) return a.score > b.score;
        if (!typed) return false;
        if (a.label.size() != b.label.size()) return a.label.size() < b.label.size();
        return a.label.compare(b.label, Qt::CaseInsensitive) < 0;
    });
    if (out.size() > limit) out.resize(limit);
    return out;
}

std::optional<Call> callAt(const QString& text, int cursor) {
    const QList<Token> tokens = tokenize(text.left(cursor));
    int depth = 0;
    int commas = 0;
    for (qsizetype i = tokens.size() - 1; i >= 0; --i) {
        const Token& t = tokens[i];
        if (t.kind == Kind::Semicolon) return std::nullopt;
        if (t.kind == Kind::Close) {
            ++depth;
        } else if (t.kind == Kind::Open) {
            if (depth > 0) {
                --depth;
                continue;
            }
            // A name right before it makes a call, unless it's SQL: SELECT (, IN (, VALUES (.
            if (i > 0 && isName(tokens[i - 1]) && !expressionWords().contains(upper(tokens[i - 1])) &&
                !tableWords().contains(upper(tokens[i - 1])) && !notCalls().contains(upper(tokens[i - 1])))
                return Call{tokens[i - 1].text, commas};
            return std::nullopt;
        } else if (t.kind == Kind::Comma && depth == 0) {
            ++commas;
        }
    }
    return std::nullopt;
}

QStringList signatures(const Catalog& catalog, const QString& function) {
    QStringList out;
    for (const CatalogFunction& f : catalog.functions) {
        if (f.name.compare(function, Qt::CaseInsensitive) != 0) continue;
        out.append(QStringLiteral("%1(%2) → %3").arg(f.name, f.arguments, f.result));
        if (out.size() == kMaxSignatures) break;
    }
    return out;
}

QString quoteIfNeeded(const QString& name, const Catalog& catalog) {
    static const QRegularExpression plain(QStringLiteral("^[a-z_][a-z0-9_$]*$"));
    if (plain.match(name).hasMatch() && !catalog.reserved.contains(name)) return name;
    return quoted(name);
}

QHash<QString, int> countNames(const QStringList& statements) {
    QHash<QString, int> counts;
    for (const QString& statement : statements)
        for (const Token& t : tokenize(statement))
            if (t.kind == Kind::Word || t.kind == Kind::Quoted) ++counts[t.text.toLower()];
    return counts;
}

}  // namespace rowan::completion
