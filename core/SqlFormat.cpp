#include "SqlFormat.h"

#include <QList>
#include <QSet>
#include <QStringList>

#include "SqlScript.h"

namespace rowan::sqlformat {
namespace {

enum class Kind { Word, Quoted, String, Number, Param, Comment, LineComment, Open, Close, Comma, Semicolon, Dot, Cast, Op };

struct Token {
    Kind kind;
    QString text;
    QString lower;  // words only
};

bool isWordStart(QChar c) { return c.isLetter() || c == u'_'; }

// Splits SQL into tokens, keeping strings, comments and quoted names whole.
QList<Token> lex(const QString& sql) {
    QList<Token> out;
    const int n = int(sql.size());
    int i = 0;
    const auto take = [&](Kind kind, int from) { out.append({kind, sql.mid(from, i - from), {}}); };
    while (i < n) {
        const QChar c = sql[i];
        const QChar next = i + 1 < n ? sql[i + 1] : QChar();
        const int from = i;
        // Comments, strings with their prefix (E'', X'', B'', N'', U&''), quoted names and
        // dollar strings, read the way the server and the statement splitter read them.
        const sqlscript::Lex piece = c.isSpace() ? sqlscript::Lex{sqlscript::Lexeme::None, i, true} : sqlscript::lexAt(sql, i);
        if (c.isSpace()) {
            ++i;
        } else if (piece.kind != sqlscript::Lexeme::None) {
            i = piece.end;
            switch (piece.kind) {
            case sqlscript::Lexeme::LineComment: take(Kind::LineComment, from); break;
            case sqlscript::Lexeme::BlockComment: take(Kind::Comment, from); break;
            case sqlscript::Lexeme::QuotedName: take(Kind::Quoted, from); break;
            default: take(Kind::String, from); break;
            }
        } else if (c == u'$' && next.isDigit()) {
            ++i;
            while (i < n && sql[i].isDigit()) ++i;
            take(Kind::Param, from);
        } else if (c.isDigit() || (c == u'.' && next.isDigit())) {
            while (i < n && (sql[i].isDigit() || sql[i] == u'.')) ++i;
            if (i < n && (sql[i] == u'e' || sql[i] == u'E')) {
                ++i;
                if (i < n && (sql[i] == u'+' || sql[i] == u'-')) ++i;
                while (i < n && sql[i].isDigit()) ++i;
            }
            take(Kind::Number, from);
        } else if (isWordStart(c)) {
            while (i < n && sqlscript::isNameChar(sql[i])) ++i;
            take(Kind::Word, from);
            out.last().lower = out.last().text.toLower();
        } else if (c == u'(') { ++i; take(Kind::Open, from); }
        else if (c == u')') { ++i; take(Kind::Close, from); }
        else if (c == u',') { ++i; take(Kind::Comma, from); }
        else if (c == u';') { ++i; take(Kind::Semicolon, from); }
        else if (c == u':' && next == u':') { i += 2; take(Kind::Cast, from); }
        else if (c == u'.') { ++i; take(Kind::Dot, from); }
        else {
            // Operators run together: <=, <>, ->>, ||, !=
            static const QString ops = QStringLiteral("+-*/<>=~!@#%^&|`?:[]");
            ++i;
            if (c != u'[' && c != u']')
                while (i < n && ops.contains(sql[i]) && sql[i] != u'[' && sql[i] != u']' &&
                       !(sql[i] == u'-' && i + 1 < n && sql[i + 1] == u'-'))
                    ++i;
            take(Kind::Op, from);
        }
    }
    return out;
}

const QSet<QString>& keywords() {
    static const QSet<QString> set = [] {
        QSet<QString> s;
        for (const char* k :
             {"select", "from", "where", "and", "or", "not", "in", "is", "null", "like", "ilike", "between", "as", "on",
              "join", "left", "right", "full", "inner", "outer", "cross", "natural", "using", "group", "by", "order",
              "having", "limit", "offset", "union", "all", "intersect", "except", "distinct", "insert", "into",
              "values", "update", "set", "delete", "returning", "with", "recursive", "case", "when", "then", "else",
              "end", "create", "table", "alter", "drop", "index", "view", "exists", "asc", "desc", "nulls", "first",
              "last", "true", "false", "any", "some", "cast", "interval", "primary", "key", "references", "default",
              "lateral", "window", "over", "partition", "filter", "fetch", "next", "rows", "row", "only", "for",
              "share", "nowait", "skip", "locked", "do", "nothing", "conflict", "begin", "commit", "rollback",
              "grant", "revoke", "truncate", "explain", "analyze", "if", "replace", "temp", "temporary", "unique",
              "constraint", "check", "foreign", "cascade", "restrict", "similar", "escape", "collate", "array",
              "materialized", "schema", "column", "add", "rename", "to", "transaction", "returns", "language",
              "function", "trigger", "each", "execute", "procedure", "sequence", "type", "domain", "vacuum"})
            s.insert(QString::fromLatin1(k));
        return s;
    }();
    return set;
}

// Clauses that take a list, broken one item per line.
bool isListClause(const QString& clause) {
    return clause == u"select" || clause == u"group" || clause == u"order" || clause == u"set" ||
           clause == u"returning" || clause == u"values" || clause == u"with" || clause == u"window";
}

bool isJoinPrefix(const QString& word) {
    return word == u"left" || word == u"right" || word == u"full" || word == u"inner" || word == u"cross" ||
           word == u"natural";
}

struct Level {
    int base = 0;            // where this level's clauses start
    int content = 0;         // tabular: where what follows a clause's keywords starts
    bool query = true;       // a statement or subquery; false inside calls and lists
    QString clause;          // the clause being written
    bool condition = false;  // in WHERE, HAVING or ON: AND and OR break
    int between = 0;         // BETWEENs waiting for their AND
    bool atStart = true;
    bool itemBreak = false;  // a list clause's first item goes on the next line
    bool distinctOn = false; // inside SELECT DISTINCT ON (…)
    int openLine = 0;        // the indent of the line its paren opened on
};

class Writer {
public:
    Writer(const QList<Token>& tokens, const Options& options) : t_(tokens), o_(options) {}

    QString run() {
        levels_ = {Level{}};
        for (pos_ = 0; pos_ < t_.size(); ++pos_) step();
        while (out_.endsWith(u' ') || out_.endsWith(u'\n')) out_.chop(1);
        return out_;
    }

private:
    const Token* peek(int ahead = 1) const {
        int i = pos_;
        for (int seen = 0; seen < ahead;) {
            ++i;
            if (i >= t_.size()) return nullptr;
            if (t_[i].kind != Kind::Comment && t_[i].kind != Kind::LineComment) ++seen;
        }
        return &t_[i];
    }
    const Token* prev() const {
        for (int i = pos_ - 1; i >= 0; --i)
            if (t_[i].kind != Kind::Comment && t_[i].kind != Kind::LineComment) return &t_[i];
        return nullptr;
    }
    bool prevIs(const char* word) const {
        const Token* p = prev();
        return p && p->kind == Kind::Word && p->lower == QLatin1String(word);
    }
    bool nextIs(const char* word) const {
        const Token* p = peek();
        return p && p->kind == Kind::Word && p->lower == QLatin1String(word);
    }
    Level& level() { return levels_.last(); }

    // Keywords take the chosen case; names, and keywords used as names, stay as written.
    QString cased(const Token& token) const {
        if (token.kind != Kind::Word || o_.keywords == KeywordCase::Keep || !keywords().contains(token.lower))
            return token.text;
        const Token* before = prev();
        if (before && before->kind == Kind::Dot) return token.text;  // t.key
        const Token* next = peek();
        if (next && (next->kind == Kind::Dot || (next->kind == Kind::Open && isFunctionKeyword(token.lower))))
            return token.text;
        return o_.keywords == KeywordCase::Upper ? token.text.toUpper() : token.text.toLower();
    }
    static bool isFunctionKeyword(const QString& w) { return w == u"left" || w == u"right" || w == u"replace"; }

    bool tabular() const { return o_.layout != Layout::Standard; }
    // A clause's items: one indent in, or tabular's content column.
    int itemIndent(const Level& lv) const { return tabular() ? lv.base + kTabularWidth : lv.base + o_.indent; }

    // Tabular: a clause's keywords in the margin, then what follows at column 10.
    void writeHead(const QString& head, Level& lv) {
        lv.content = lv.base + kTabularWidth;
        if (o_.layout == Layout::TabularRight && head.size() < kTabularWidth)
            out_ += QString(kTabularWidth - 1 - int(head.size()), u' ');
        out_ += head;
        out_ += head.size() < kTabularWidth - (o_.layout == Layout::TabularRight ? 1 : 0)
                    ? QString(o_.layout == Layout::TabularRight ? 1 : kTabularWidth - int(head.size()), u' ')
                    : QStringLiteral(" ");
        fresh_ = true;
    }

    void newline(int indent) {
        while (out_.endsWith(u' ')) out_.chop(1);
        if (!out_.isEmpty() && !out_.endsWith(u'\n')) out_ += u'\n';
        lineIndent_ = indent;
        out_ += QString(indent, u' ');
        fresh_ = true;
    }

    void put(const QString& text, bool spaceBefore = true) {
        if (!fresh_ && spaceBefore && !out_.isEmpty() && !out_.endsWith(u' ') && !out_.endsWith(u'\n')) out_ += u' ';
        out_ += text;
        fresh_ = false;
    }

    // Whether this word starts a clause at the current query level.
    bool startsClause(const Token& token) const {
        const Token* before = prev();
        if (before && before->kind == Kind::Dot) return false;
        const QString& w = token.lower;
        if (w == u"select") return true;
        if (w == u"from") return !prevIs("delete") && !prevIs("distinct");
        if (w == u"where" || w == u"having" || w == u"limit" || w == u"offset" || w == u"returning" ||
            w == u"union" || w == u"intersect" || w == u"except" || w == u"values" || w == u"window" ||
            w == u"fetch")
            return true;
        if (w == u"group" || w == u"order") return nextIs("by");
        if (w == u"with") return levels_.last().atStart;
        if (w == u"insert" || w == u"delete") return !prevIs("on");
        if (w == u"update") return !prevIs("on") && !prevIs("for") && !prevIs("do");
        if (w == u"set") return !levels_.last().atStart;  // SET search_path … is a statement, not a clause
        if (w == u"join")
            return !(before && before->kind == Kind::Word && (isJoinPrefix(before->lower) || before->lower == u"outer"));
        if (isJoinPrefix(w)) return nextIs("join") || nextIs("outer") || (w == u"natural" && nextIs("left")) ||
                                    (w == u"natural" && nextIs("inner"));
        if (w == u"on") return nextIs("conflict");
        return false;
    }

    // A list clause's first item starts its own line, after modifiers like DISTINCT.
    bool isModifier(const Token& tok, const Level& lv) const {
        if (tok.kind != Kind::Word) return false;
        const QString& w = tok.lower;
        return (lv.clause == u"select" && (w == u"distinct" || w == u"all")) ||
               ((lv.clause == u"group" || lv.clause == u"order") && w == u"by") ||
               (lv.clause == u"select" && w == u"on" && prevIs("distinct"));
    }

    void step() {
        const Token& tok = t_[pos_];
        Level& lv = level();
        if (lv.query && lv.itemBreak && tok.kind != Kind::Comment && tok.kind != Kind::LineComment) {
            if (isModifier(tok, lv)) {
                put(cased(tok));
                if (tok.lower == u"on") {  // DISTINCT ON (…) stays on SELECT's line
                    lv.itemBreak = false;
                    lv.distinctOn = true;
                }
                return;
            }
            lv.itemBreak = false;
            if (!(tok.kind == Kind::Word && startsClause(tok))) newline(itemIndent(lv));
        }

        switch (tok.kind) {
        case Kind::LineComment:
            put(tok.text);
            newline(lineIndent_);
            return;
        case Kind::Comment:
            put(tok.text);
            return;
        case Kind::Semicolon:
            while (out_.endsWith(u' ') || out_.endsWith(u'\n')) out_.chop(1);
            out_ += QStringLiteral(";\n\n");
            levels_ = {Level{}};
            lineIndent_ = 0;
            fresh_ = true;
            return;
        case Kind::Comma:
            while (out_.endsWith(u' ')) out_.chop(1);
            if (lv.query && isListClause(lv.clause)) {
                const int item = lv.clause == u"with" && !tabular() ? lv.base : itemIndent(lv);
                if (o_.commas == Commas::Leading) {
                    newline(qMax(lv.base, item - 2));
                    out_ += QStringLiteral(", ");
                    fresh_ = true;
                } else {
                    out_ += u',';
                    newline(item);
                }
            } else {
                out_ += u',';
                fresh_ = false;
            }
            return;
        case Kind::Open: {
            const Token* next = peek();
            const bool subquery = next && next->kind == Kind::Word &&
                                  (next->lower == u"select" || next->lower == u"with" || next->lower == u"values");
            const Token* before = prev();
            // A call hugs its name, like count(*); a table's column list and keywords keep a space.
            const bool named = before && (before->kind == Kind::Word || before->kind == Kind::Quoted);
            const bool keyword = named && before->kind == Kind::Word && keywords().contains(before->lower) &&
                                 !isFunctionKeyword(before->lower) && before->lower != u"any" &&
                                 before->lower != u"cast" && before->lower != u"array" && before->lower != u"some";
            const bool definition = lv.query && (lv.clause == u"insert" || lv.clause.isEmpty());
            const bool hug = named && !keyword && !definition;
            const bool afterOpen = before && (before->kind == Kind::Open || before->kind == Kind::Dot);
            put(QStringLiteral("("), !hug && !afterOpen);
            lv.atStart = false;
            Level inner;
            inner.query = subquery;
            inner.openLine = lineIndent_;
            inner.base = lineIndent_ + o_.indent;
            if (tabular() && subquery) {  // under the clause's content, closing there too
                inner.base = lv.query && lv.content > 0 ? lv.content : lineIndent_ + kTabularWidth;
                inner.openLine = inner.base;
            }
            levels_.append(inner);
            if (subquery) newline(inner.base);
            else fresh_ = true;  // nothing between ( and what follows
            return;
        }
        case Kind::Close: {
            const Level closing = lv;
            if (levels_.size() > 1) levels_.removeLast();
            // A subquery's ) goes on its own line at its indent; any other hugs what's before it.
            if (closing.query) newline(closing.openLine);
            else
                while (out_.endsWith(u' ')) out_.chop(1);
            out_ += u')';
            fresh_ = false;
            Level& outer = level();
            if (outer.distinctOn) {  // the list starts after DISTINCT ON (…)
                outer.distinctOn = false;
                outer.itemBreak = true;
            }
            return;
        }
        case Kind::Dot:
            while (out_.endsWith(u' ')) out_.chop(1);
            out_ += u'.';
            fresh_ = true;
            return;
        case Kind::Cast:
            while (out_.endsWith(u' ')) out_.chop(1);
            out_ += QStringLiteral("::");
            fresh_ = true;
            return;
        case Kind::Op: {
            if (tok.text == u"[" || tok.text == u"]") {
                while (out_.endsWith(u' ')) out_.chop(1);
                out_ += tok.text;
                fresh_ = tok.text == u"[";
                return;
            }
            // A sign after an operator, a paren, a comma or a keyword stays on its number.
            const Token* before = prev();
            const bool unary = (tok.text == u"-" || tok.text == u"+") &&
                               (!before || before->kind == Kind::Op || before->kind == Kind::Open ||
                                before->kind == Kind::Comma ||
                                (before->kind == Kind::Word && keywords().contains(before->lower) &&
                                 before->lower != u"null" && before->lower != u"true" &&
                                 before->lower != u"false" && before->lower != u"end"));
            put(tok.text);
            if (unary) fresh_ = true;
            lv.atStart = false;
            return;
        }
        case Kind::Word:
            break;
        default:
            put(tok.text);
            lv.atStart = false;
            return;
        }

        const QString& w = tok.lower;
        if (lv.query && startsClause(tok) && tabular()) {
            if (!(lv.atStart && fresh_) && !out_.isEmpty()) newline(lv.base);
            // The whole head goes in the margin: GROUP BY, LEFT OUTER JOIN, UNION ALL, INSERT INTO.
            QString head = cased(tok);
            const auto take = [&](std::initializer_list<const char*> words) {
                for (const char* word : words)
                    if (nextIs(word)) {
                        ++pos_;
                        head += u' ' + cased(t_[pos_]);
                        return true;
                    }
                return false;
            };
            if (w == u"group" || w == u"order") take({"by"});
            else if (isJoinPrefix(w)) {
                take({"outer", "inner", "left"});
                take({"outer"});
                take({"join"});
            } else if (w == u"union" || w == u"intersect" || w == u"except") take({"all", "distinct"});
            else if (w == u"insert") take({"into"});
            else if (w == u"delete") take({"from"});
            else if (w == u"on") take({"conflict"});
            writeHead(head, lv);
            lv.atStart = false;
            lv.between = 0;
            lv.condition = w == u"where" || w == u"having";
            lv.clause = (w == u"join" || isJoinPrefix(w)) ? QStringLiteral("join")
                        : w == u"on"                      ? QStringLiteral("on conflict")
                                                          : w;
            if (w == u"union" || w == u"intersect" || w == u"except") {
                lv.clause.clear();
                lv.atStart = true;
                newline(lv.base);
            }
            // The first item stays on the head's line, at column 10.
            return;
        }
        if (lv.query && startsClause(tok)) {
            if (!(lv.atStart && fresh_) && !out_.isEmpty()) newline(lv.base);
            put(cased(tok));
            lv.atStart = false;
            lv.between = 0;
            lv.condition = w == u"where" || w == u"having";
            lv.clause = (w == u"join" || isJoinPrefix(w)) ? QStringLiteral("join")
                        : w == u"on"                      ? QStringLiteral("on conflict")
                                                          : w;
            if (w == u"union" || w == u"intersect" || w == u"except") {
                // UNION ALL stays together; the next SELECT starts its own line.
                if (nextIs("all") || nextIs("distinct")) {
                    ++pos_;
                    put(cased(t_[pos_]));
                }
                lv.clause.clear();
                lv.atStart = true;
                newline(lv.base);
                return;
            }
            lv.itemBreak = isListClause(lv.clause) && lv.clause != u"with";
            return;
        }

        if (lv.query) {
            if (w == u"on" && lv.clause == u"join") {
                lv.condition = true;
            } else if (w == u"between") {
                ++lv.between;
            } else if ((w == u"and" || w == u"or") && lv.condition && !prevIs("between")) {
                if (w == u"and" && lv.between > 0) {
                    --lv.between;
                } else if (tabular()) {
                    newline(lv.base);
                    writeHead(cased(tok), lv);
                    return;
                } else {
                    newline(lv.base + o_.indent);
                    put(cased(tok));
                    return;
                }
            }
        }
        put(cased(tok));
        lv.atStart = false;
    }

    const QList<Token>& t_;
    const Options& o_;
    QList<Level> levels_;
    QString out_;
    int pos_ = 0;
    int lineIndent_ = 0;
    bool fresh_ = true;  // nothing written on this line yet
};

}  // namespace

QString format(const QString& sql, const Options& options) {
    return Writer(lex(sql), options).run();
}

QString uglify(const QString& sql) {
    const QList<Token> tokens = lex(sql);
    QString out;
    Kind last = Kind::Semicolon;
    const Token* previous = nullptr;
    bool first = true;
    for (const Token& tok : tokens) {
        // A call hugs its parenthesis; a keyword before one keeps its space: IN (1, 2).
        const bool call = previous && (previous->kind == Kind::Quoted ||
                                       (previous->kind == Kind::Word &&
                                        (!keywords().contains(previous->lower) || previous->lower == u"left" ||
                                         previous->lower == u"right" || previous->lower == u"replace")));
        // No space after ( . :: or before ) , ; . :: — the rest get one.
        const bool tight = !first && (last == Kind::Open || last == Kind::Dot || last == Kind::Cast || tok.kind == Kind::Close ||
                                      tok.kind == Kind::Comma || tok.kind == Kind::Semicolon || tok.kind == Kind::Dot ||
                                      tok.kind == Kind::Cast || (tok.kind == Kind::Open && call));
        if (!first && !tight) out += u' ';
        if (tok.kind == Kind::LineComment) {
            // A -- comment holding */ or /* would end early or never end as a block one.
            QString body = tok.text.mid(2).trimmed();
            body.replace(QStringLiteral("*/"), QStringLiteral("* /")).replace(QStringLiteral("/*"), QStringLiteral("/ *"));
            out += QStringLiteral("/* ") + body + QStringLiteral(" */");
        } else {
            out += tok.text;
        }
        last = tok.kind;
        previous = &tok;
        first = false;
    }
    return out;
}

}  // namespace rowan::sqlformat
