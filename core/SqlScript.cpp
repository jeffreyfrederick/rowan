#include "SqlScript.h"

#include <QStringList>

namespace rowan::sqlscript {

bool isNameChar(QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'$'; }

namespace {

bool isTagChar(QChar c) { return c.isLetterOrNumber() || c == u'_'; }

// A dollar quote opens at $$ or $tag$. Returns the delimiter, or empty.
QString dollarTag(const QString& s, int i) {
    int j = i + 1;
    while (j < s.size() && isTagChar(s[j])) ++j;
    if (j < s.size() && s[j] == u'$' && !(j > i + 1 && s[i + 1].isDigit())) return s.mid(i, j - i + 1);
    return {};
}

// A '' or "" body from the opening quote at i; doubled quotes stay inside.
Lex quoted(const QString& s, int i, bool escapes, Lexeme kind) {
    const QChar q = s[i];
    const int n = int(s.size());
    ++i;
    while (i < n) {
        if (escapes && s[i] == u'\\') {
            i += 2;
        } else if (s[i] == q) {
            if (i + 1 < n && s[i + 1] == q) i += 2;
            else return {kind, i + 1, true};
        } else {
            ++i;
        }
    }
    return {kind, n, false};
}

}  // namespace

Lex lexAt(const QString& s, int i, bool backslashQuotes) {
    const int n = int(s.size());
    if (i < 0 || i >= n) return {Lexeme::None, i, true};
    const QChar c = s[i];
    const QChar next = i + 1 < n ? s[i + 1] : QChar();
    const bool afterName = i > 0 && isNameChar(s[i - 1]);

    if (c == u'-' && next == u'-') {
        // A carriage return ends it too, as it does for the server.
        int end = i + 2;
        while (end < n && s[end] != u'\n' && s[end] != u'\r') ++end;
        return end >= n ? Lex{Lexeme::LineComment, n, false} : Lex{Lexeme::LineComment, end, true};
    }
    if (c == u'/' && next == u'*') {
        int depth = 1;  // Postgres block comments nest
        i += 2;
        while (i < n) {
            if (s[i] == u'/' && i + 1 < n && s[i + 1] == u'*') {
                ++depth;
                i += 2;
            } else if (s[i] == u'*' && i + 1 < n && s[i + 1] == u'/') {
                i += 2;
                if (--depth == 0) return {Lexeme::BlockComment, i, true};
            } else {
                ++i;
            }
        }
        return {Lexeme::BlockComment, n, false};
    }
    if (!afterName) {
        // A string's prefix belongs to it: E'…', X'…', B'…', N'…', U&'…' and U&"…".
        const QChar p = c.toUpper();
        if (next == u'\'' && p == u'E') return quoted(s, i + 1, true, Lexeme::String);
        if (next == u'\'' && (p == u'X' || p == u'B' || p == u'N')) return quoted(s, i + 1, backslashQuotes, Lexeme::String);
        if (p == u'U' && next == u'&' && i + 2 < n && (s[i + 2] == u'\'' || s[i + 2] == u'"'))
            return s[i + 2] == u'"' ? quoted(s, i + 2, false, Lexeme::QuotedName)
                                    : quoted(s, i + 2, backslashQuotes, Lexeme::String);
    }
    if (c == u'\'') {
        const bool escapes = backslashQuotes || (i > 0 && (s[i - 1] == u'E' || s[i - 1] == u'e') &&
                                                 (i < 2 || !isNameChar(s[i - 2])));
        return quoted(s, i, escapes, Lexeme::String);
    }
    if (c == u'"') return quoted(s, i, false, Lexeme::QuotedName);
    if (c == u'$' && !afterName) {
        const QString tag = dollarTag(s, i);
        if (!tag.isEmpty()) {
            const int end = int(s.indexOf(tag, i + tag.size()));
            return end < 0 ? Lex{Lexeme::DollarString, n, false} : Lex{Lexeme::DollarString, end + int(tag.size()), true};
        }
    }
    return {Lexeme::None, i, true};
}

namespace {

int skipToken(const QString& s, int i, bool backslashQuotes = false) { return lexAt(s, i, backslashQuotes).end; }

bool isComment(const QString& s, int i) {
    return i + 1 < s.size() && ((s[i] == u'-' && s[i + 1] == u'-') || (s[i] == u'/' && s[i + 1] == u'*'));
}

// First position holding real SQL, past whitespace and comments.
int skipBlank(const QString& s, int i, int end) {
    while (i < end) {
        if (s[i].isSpace()) ++i;
        else if (isComment(s, i)) i = skipToken(s, i);
        else break;
    }
    return i;
}

}  // namespace

QList<SqlStatement> split(const QString& script) {
    QList<SqlStatement> out;
    const auto flush = [&](int start, int end) {
        const int first = skipBlank(script, start, end);
        if (first >= end) return;
        int last = end;
        while (last > first && script[last - 1].isSpace()) --last;
        out.append({script.mid(first, last - first), first});
    };

    int start = 0;
    int i = 0;
    while (i < script.size()) {
        const int next = skipToken(script, i);
        if (next != i) {
            i = next;
        } else if (script[i] == u';') {
            flush(start, i);
            start = ++i;
        } else {
            ++i;
        }
    }
    flush(start, int(script.size()));
    return out;
}

int indexAt(const QList<SqlStatement>& statements, int position) {
    int best = 0;
    for (int i = 0; i < statements.size(); ++i)
        if (statements[i].offset <= position) best = i;
    return best;
}

int indexAt(const QString& script, const QList<SqlStatement>& statements, int position) {
    if (statements.isEmpty()) return -1;
    int next = -1;
    for (int i = 0; i < statements.size(); ++i) {
        const int start = statements[i].offset;
        const int end = start + int(statements[i].text.size());
        if (position >= start && position <= end) return i;
        if (start > position) {
            next = i;
            break;
        }
    }
    if (next < 0) return int(statements.size()) - 1;  // past the last one
    if (next == 0) return 0;                           // above the first
    const int prev = next - 1;
    const int prevEnd = statements[prev].offset + int(statements[prev].text.size());
    const int nextStart = statements[next].offset;
    // On the line the one before ends on: after its ; or in a comment trailing it.
    if (!script.mid(prevEnd, position - prevEnd).contains(u'\n')) return prev;
    // The comments right above the next one are its own: no blank line or ; between,
    // and none sharing a line with the statement before.
    QList<std::pair<int, int>> comments;
    for (int i = prevEnd; i < nextStart;) {
        const Lex lex = lexAt(script, i);
        if (lex.kind == Lexeme::LineComment || lex.kind == Lexeme::BlockComment) {
            comments.append({i, qMin(lex.end, nextStart)});
            i = qMax(i + 1, lex.end);
        } else {
            ++i;
        }
    }
    int attached = nextStart;
    for (qsizetype c = comments.size() - 1; c >= 0; --c) {
        const QString between = script.mid(comments[c].second, attached - comments[c].second);
        if (between.contains(u';') || between.count(u'\n') >= 2) break;
        if (!script.mid(prevEnd, comments[c].first - prevEnd).contains(u'\n')) break;
        attached = comments[c].first;
    }
    const int lineStart = int(script.lastIndexOf(u'\n', qMax(0, attached - 1))) + 1;
    return position >= qMax(lineStart, prevEnd) ? next : prev;
}

QString firstKeyword(const QString& statement) {
    int i = skipBlank(statement, 0, int(statement.size()));
    const int start = i;
    while (i < statement.size() && statement[i].isLetter()) ++i;
    return statement.mid(start, i - start).toUpper();
}

namespace {

struct Word {
    QString text;
    int pos = 0;
};

// Words, quoted names and dots outside any parentheses, with strings and comments skipped.
// Top-level words, or with nested true every word at any depth.
QList<Word> words(const QString& sql, bool nested = false, bool backslashQuotes = false) {
    QList<Word> out;
    const int n = int(sql.size());
    int depth = 0;
    for (int i = 0; i < n;) {
        const QChar c = sql[i];
        const Lex lex = lexAt(sql, i, backslashQuotes);
        if (lex.kind == Lexeme::QuotedName) {
            if (depth == 0 || nested) out.append({sql.mid(i, lex.end - i), i});
            i = lex.end;
        } else if (lex.kind != Lexeme::None) {
            i = lex.end;
        } else if (c == u'(') {
            ++depth;
            ++i;
        } else if (c == u')') {
            depth = qMax(0, depth - 1);
            ++i;
        } else if (c.isLetter() || c == u'_') {
            const int from = i;
            while (i < n && isNameChar(sql[i])) ++i;
            if (depth == 0 || nested) out.append({sql.mid(from, i - from), from});
        } else if (isNameChar(c)) {
            while (i < n && isNameChar(sql[i])) ++i;  // a number or $1
        } else if (c == u'.' && depth == 0) {
            out.append({QStringLiteral("."), i});
            ++i;
        } else {
            ++i;
        }
    }
    return out;
}

QStringList topLevelWords(const QString& sql, bool nested = false, bool backslashQuotes = false) {
    QStringList out;
    for (const Word& w : words(sql, nested, backslashQuotes)) out.append(w.text);
    return out;
}

bool is(const QString& word, const char* keyword) { return word.compare(QLatin1String(keyword), Qt::CaseInsensitive) == 0; }

// Where the statement EXPLAIN shows starts, and whether ANALYZE runs it; -1 when it
// isn't an EXPLAIN. Options come as EXPLAIN ANALYZE VERBOSE … or EXPLAIN (ANALYZE,
// BUFFERS) …, ANALYSE being the same word. An ANALYZE option counts as on whatever
// its value, so a doubtful one asks.
int explained(const QString& sql, bool backslashQuotes, bool* analyze) {
    *analyze = false;
    const QList<Word> top = words(sql, false, backslashQuotes);
    if (top.isEmpty() || !is(top[0].text, "explain")) return -1;
    int i = skipBlank(sql, top[0].pos + int(top[0].text.size()), int(sql.size()));
    if (i < sql.size() && sql[i] == u'(') {
        const int from = i;
        int depth = 0;
        while (i < sql.size()) {
            const int next = skipToken(sql, i, backslashQuotes);
            if (next != i) {
                i = next;
                continue;
            }
            const QChar c = sql[i++];
            if (c == u'(') ++depth;
            else if (c == u')' && --depth == 0) break;
        }
        for (const QString& w : topLevelWords(sql.mid(from, i - from), true, backslashQuotes))
            if (is(w, "analyze") || is(w, "analyse")) *analyze = true;
        return skipBlank(sql, i, int(sql.size()));
    }
    int after = top[0].pos + int(top[0].text.size());
    for (int k = 1; k < top.size(); ++k) {
        if (is(top[k].text, "analyze") || is(top[k].text, "analyse")) *analyze = true;
        else if (!is(top[k].text, "verbose")) break;
        after = top[k].pos + int(top[k].text.size());
    }
    return skipBlank(sql, after, int(sql.size()));
}

enum class Kind { Plain, Read, Write };

constexpr int kMaxExplainDepth = 4;

Kind classify(const QString& sql, bool backslashQuotes, int level = 0) {
    const QList<Word> top = words(sql, false, backslashQuotes);
    const QList<Word> nested = words(sql, true, backslashQuotes);
    QStringList all;
    for (const Word& w : nested) all.append(w.text);
    if (all.isEmpty()) return top.isEmpty() && skipBlank(sql, 0, int(sql.size())) >= sql.size() ? Kind::Read : Kind::Write;
    // (SELECT …) UNION (SELECT …) starts inside its parentheses.
    const int first = skipBlank(sql, 0, int(sql.size()));
    const bool parenthesized = first < sql.size() && sql[first] == u'(';
    if (top.isEmpty() && !parenthesized) return Kind::Write;
    const QString verb = (parenthesized ? all[0] : top[0].text).toLower();

    if (verb == u"explain" && !parenthesized) {
        bool analyze = false;
        const int inner = explained(sql, backslashQuotes, &analyze);
        if (!analyze) return Kind::Plain;  // only plans; nothing runs
        if (inner < 0 || level >= kMaxExplainDepth) return Kind::Write;
        return classify(sql.mid(inner), backslashQuotes, level + 1) == Kind::Plain ? Kind::Plain : Kind::Write;
    }

    static const QStringList queries{"select", "with", "values", "table", "show"};
    static const QStringList control{"set", "reset", "begin", "start", "commit", "end", "rollback", "abort",
                                     "savepoint", "release", "fetch", "move", "close", "declare", "discard",
                                     "listen", "unlisten"};
    const bool query = queries.contains(verb);
    if (!query && !control.contains(verb)) return Kind::Write;
    // COMMIT PREPARED finishes another transaction's writes.
    if ((verb == u"commit" || verb == u"rollback") && top.size() > 1 && is(top[1].text, "prepared")) return Kind::Write;

    // A read can still change data deep inside: a WITH that deletes, SELECT … INTO a
    // new table. Row locks (FOR UPDATE, FOR NO KEY UPDATE) change nothing, but only
    // when the words touch: substring(… for 2)) UPDATE or AS key) UPDATE is a write.
    const auto touching = [&](int a, int b) {
        return a >= 0 && skipBlank(sql, nested[a].pos + int(nested[a].text.size()), int(sql.size())) == nested[b].pos;
    };
    const auto lockClause = [&](int i) {
        if (i < 1) return false;
        if (is(all[i - 1], "for")) return touching(i - 1, i);
        return i >= 3 && is(all[i - 1], "key") && is(all[i - 2], "no") && is(all[i - 3], "for") &&
               touching(i - 3, i - 2) && touching(i - 2, i - 1) && touching(i - 1, i);
    };
    for (int i = 0; i < all.size(); ++i) {
        const QString w = all[i].toLower();
        const bool locking = w == u"update" && lockClause(i);
        if (w == u"insert" || w == u"delete" || w == u"merge" || w == u"truncate" || w == u"into" ||
            (w == u"update" && !locking))
            return Kind::Write;
    }
    return query ? Kind::Plain : Kind::Read;
}

QString unfilteredIn(const QString& statement, bool backslashQuotes, int level = 0) {
    bool analyze = false;
    const int inner = explained(statement, backslashQuotes, &analyze);
    if (inner >= 0)
        return analyze && level < kMaxExplainDepth ? unfilteredIn(statement.mid(inner), backslashQuotes, level + 1) : QString();

    const QStringList words = topLevelWords(statement, false, backslashQuotes);
    // Past any WITH list (its bodies sit in parentheses) to the statement's verb.
    int verb = -1;
    for (int i = 0; i < words.size(); ++i) {
        if (is(words[i], "update") || is(words[i], "delete")) {
            verb = i;
            break;
        }
        if (is(words[i], "select") || is(words[i], "insert") || is(words[i], "merge") || is(words[i], "values")) return {};
        if (i == 0 && !is(words[i], "with")) return {};
    }
    if (verb < 0) return {};
    const bool update = is(words[verb], "update");
    int at = verb + 1;
    if (!update) {
        if (at >= words.size() || !is(words[at], "from")) return {};
        ++at;
    }
    if (at < words.size() && is(words[at], "only")) ++at;
    if (at >= words.size()) return {};
    QString table = words[at];
    while (at + 2 < words.size() && words[at + 1] == u".") {
        table += u'.' + words[at + 2];
        at += 2;
    }
    for (int i = at + 1; i < words.size(); ++i)
        if (is(words[i], "where")) return {};
    return (update ? QStringLiteral("UPDATE ") : QStringLiteral("DELETE FROM ")) + table;
}

// More than one statement: a ; outside strings and comments with more SQL after it.
// Sent without bound values, the simple protocol runs every one of them.
bool severalStatements(const QString& sql, bool backslashQuotes) {
    const int n = int(sql.size());
    for (int i = 0; i < n;) {
        const Lex lex = lexAt(sql, i, backslashQuotes);
        if (lex.kind != Lexeme::None) {
            i = qMax(i + 1, lex.end);
            continue;
        }
        if (sql[i++] != u';') continue;
        int rest = i;
        while ((rest = skipBlank(sql, rest, n)) < n && sql[rest] == u';') ++rest;
        if (rest < n) return true;
    }
    return false;
}

}  // namespace

QString unfilteredWrite(const QString& statement) {
    // Both readings of backslashes in strings, so a WHERE that only one of them sees still asks.
    const QString hit = unfilteredIn(statement, false);
    return hit.isEmpty() ? unfilteredIn(statement, true) : hit;
}

bool isRead(const QString& statement) {
    if (severalStatements(statement, false) || severalStatements(statement, true)) return false;
    return classify(statement, false) != Kind::Write && classify(statement, true) != Kind::Write;
}

bool isPlainQuery(const QString& statement) {
    if (severalStatements(statement, false) || severalStatements(statement, true)) return false;
    return classify(statement, false) == Kind::Plain && classify(statement, true) == Kind::Plain;
}

bool undoesReadOnly(const QString& statement) {
    const QStringList top = topLevelWords(statement);
    if (top.isEmpty()) return false;
    const QString verb = top[0].toLower();
    // READ WRITE as a transaction mode.
    const bool modes = verb == u"begin" || verb == u"start" || (verb == u"set" && top.size() > 1 &&
                                                                (is(top[1], "transaction") || is(top[1], "session")));
    if (modes)
        for (int i = 0; i + 1 < top.size(); ++i)
            if (is(top[i], "read") && is(top[i + 1], "write")) return true;
    // The settings themselves, by SET, set_config() or inside a function body; names
    // can sit in strings and dollar quotes, so this reads the whole text.
    const QString text = statement.toLower();
    if (!text.contains(QLatin1String("transaction_read_only"))) return false;
    if (verb == u"set" || verb == u"alter" || verb == u"do" || verb == u"call") return true;
    return text.contains(QLatin1String("set_config"));
}

QString statementLabel(const QString& script, int offset) {
    // The lines directly above, nearest first; a blank line or code ends the run of comments.
    int lineEnd = int(script.lastIndexOf(QLatin1Char('\n'), qMax(0, offset - 1)));
    // Text before the statement on its own line isn't a comment above it.
    if (lineEnd >= 0 && !script.mid(lineEnd + 1, offset - lineEnd - 1).trimmed().isEmpty()) return {};
    while (lineEnd >= 0) {
        // lastIndexOf counts a negative start from the end, so the first line is found by hand.
        const int lineStart = lineEnd > 0 ? int(script.lastIndexOf(QLatin1Char('\n'), lineEnd - 1)) + 1 : 0;
        const QString line = script.mid(lineStart, lineEnd - lineStart).trimmed();
        if (!line.startsWith(QLatin1String("--"))) return {};
        const QString body = line.mid(2).trimmed();
        for (const char* key : {"name", "label", "tab"}) {
            const QString k = QLatin1String(key);
            if (body.startsWith(k, Qt::CaseInsensitive) && body.mid(k.size()).trimmed().startsWith(QLatin1Char(':'))) {
                const QString label = body.mid(k.size()).trimmed().mid(1).trimmed();
                if (!label.isEmpty()) return label;
            }
        }
        lineEnd = lineStart - 1;
    }
    return {};
}

QString withRowLimit(const QString& statement, int limit) {
    if (limit <= 0) return statement;
    const QStringList words = topLevelWords(statement);
    if (words.isEmpty()) return statement;
    // The verb past any WITH list: only a SELECT gets a limit.
    bool select = false;
    for (int i = 0; i < words.size(); ++i) {
        if (is(words[i], "select")) {
            select = true;
            break;
        }
        if (is(words[i], "insert") || is(words[i], "update") || is(words[i], "delete") || is(words[i], "merge") ||
            is(words[i], "values") || is(words[i], "table") || (i == 0 && !is(words[i], "with")))
            return statement;
    }
    if (!select) return statement;
    for (int i = 0; i < words.size(); ++i) {
        if (is(words[i], "limit") || is(words[i], "fetch") || is(words[i], "into")) return statement;
        if (is(words[i], "for") && i + 1 < words.size() &&
            (is(words[i + 1], "update") || is(words[i + 1], "share") || is(words[i + 1], "no") || is(words[i + 1], "key")))
            return statement;  // LIMIT would have to go before FOR UPDATE; leave it to the user
    }
    // On its own line, so a comment ending the statement can't swallow it.
    return statement + QStringLiteral("\nLIMIT %1").arg(limit);
}

QString quoteIdent(const QString& name) {
    QString out = name;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

QString quoteLiteral(const QString& value) {
    QString out = value;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

}  // namespace rowan::sqlscript
