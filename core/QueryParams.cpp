#include "QueryParams.h"

#include <QRegularExpression>
#include <QObject>
#include <QSet>

#include <algorithm>

#include "SqlScript.h"

namespace rowan::queryparams {

namespace {

bool isNameStart(QChar c) { return c.isLetter() || c == u'_'; }
bool isNameChar(QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'.'; }

// A placeholder name runs over letters, digits, _ and dots, but doesn't end in a dot.
int nameEnd(const QString& s, int from) {
    int end = from;
    while (end < s.size() && isNameChar(s[end])) ++end;
    while (end > from && s[end - 1] == u'.') --end;
    return end;
}

bool isName(const QString& name) {
    if (name.isEmpty() || !isNameStart(name[0]) || name.endsWith(u'.')) return false;
    return std::all_of(name.begin(), name.end(), isNameChar);
}

// Words a value can follow, so a ? after one is a parameter, not jsonb's operator.
bool takesValue(const QString& word) {
    static const QSet<QString> words = {
        QStringLiteral("SELECT"),  QStringLiteral("WHERE"),  QStringLiteral("AND"),     QStringLiteral("OR"),
        QStringLiteral("NOT"),     QStringLiteral("IN"),     QStringLiteral("IS"),      QStringLiteral("BETWEEN"),
        QStringLiteral("LIKE"),    QStringLiteral("ILIKE"),  QStringLiteral("SIMILAR"), QStringLiteral("ESCAPE"),
        QStringLiteral("CASE"),    QStringLiteral("WHEN"),   QStringLiteral("THEN"),    QStringLiteral("ELSE"),
        QStringLiteral("VALUES"),  QStringLiteral("SET"),    QStringLiteral("TO"),      QStringLiteral("LIMIT"),
        QStringLiteral("OFFSET"),  QStringLiteral("FETCH"),  QStringLiteral("FIRST"),   QStringLiteral("NEXT"),
        QStringLiteral("BY"),      QStringLiteral("ON"),     QStringLiteral("AS"),      QStringLiteral("RETURN"),
        QStringLiteral("ANY"),     QStringLiteral("ALL"),    QStringLiteral("SOME"),    QStringLiteral("DISTINCT"),
        QStringLiteral("HAVING"),  QStringLiteral("DEFAULT"), QStringLiteral("ARRAY"),  QStringLiteral("INTERVAL"),
        QStringLiteral("ZONE"),
    };
    return words.contains(word.toUpper());
}

class Scanner {
public:
    Scanner(const QString& sql, Format format, bool inStrings) : s_(sql), format_(format), inStrings_(inStrings) {}

    QList<Placeholder> run() {
        const int n = int(s_.size());
        int i = 0;
        while (i < n) {
            const QChar c = s_[i];
            const QChar next = i + 1 < n ? s_[i + 1] : QChar();
            const sqlscript::Lex lex = sqlscript::lexAt(s_, i);
            if (lex.kind != sqlscript::Lexeme::None) {
                // Comments, strings, quoted names and dollar quotes, read as the server reads them.
                if (lex.kind == sqlscript::Lexeme::String && inStrings_) scanString(i, lex);
                if (lex.kind != sqlscript::Lexeme::LineComment && lex.kind != sqlscript::Lexeme::BlockComment)
                    valueBefore_ = true;
                i = lex.end;
            } else if (c.isSpace()) {
                ++i;
            } else if (c == u':' && next == u':') {  // a cast, never :name
                i += 2;
                valueBefore_ = false;
            } else if (c == u':' && !subscripts_.isEmpty() && subscripts_.last() && format_ == Format::Colon) {
                // arr[1:n] is a slice; ARRAY[:a, :b] still holds parameters
                ++i;
                valueBefore_ = false;
            } else if (c == u'[') {
                subscripts_.append(valueBefore_);  // after a value it's a subscript, after ARRAY a list
                valueBefore_ = false;
                ++i;
            } else if (c == u']') {
                if (!subscripts_.isEmpty()) subscripts_.removeLast();
                valueBefore_ = true;
                ++i;
            } else if (format_ == Format::Question && c == u'?') {
                i = question(i);
            } else if (const int length = matchAt(i, false)) {
                i += length;
                valueBefore_ = true;
            } else if (c == u'$') {  // $1, a positional parameter of the server's own
                ++i;
                while (i < n && s_[i].isDigit()) ++i;
                valueBefore_ = true;
            } else if (isNameStart(c)) {
                int end = i;
                while (end < n && sqlscript::isNameChar(s_[end])) ++end;
                valueBefore_ = !takesValue(s_.mid(i, end - i));
                i = end;
            } else if (c.isDigit()) {
                while (i < n && (s_[i].isLetterOrNumber() || s_[i] == u'.')) ++i;
                valueBefore_ = true;
            } else {
                valueBefore_ = c == u')' || c == u']';
                ++i;
            }
        }
        return out_;
    }

private:
    // The placeholder starting at i, in the chosen format: its length, or 0.
    int matchAt(int i, bool inString, bool backslashes = false) {
        const int n = int(s_.size());
        const QChar c = s_[i];
        const QChar next = i + 1 < n ? s_[i + 1] : QChar();
        int length = 0;
        QString name;
        switch (format_) {
        case Format::Colon:
            if (c == u':' && isNameStart(next) && (i == 0 || s_[i - 1] != u':')) {
                const int end = nameEnd(s_, i + 1);
                name = s_.mid(i + 1, end - i - 1);
                length = end - i;
            }
            break;
        case Format::Percent:
            if (c == u'%' && isNameStart(next)) {
                const int end = nameEnd(s_, i + 1);
                if (end < n && s_[end] == u'%') {
                    name = s_.mid(i + 1, end - i - 1);
                    length = end + 1 - i;
                }
            }
            break;
        case Format::Dollar:
            if (c == u'$' && isNameStart(next)) {
                const int end = nameEnd(s_, i + 1);
                name = s_.mid(i + 1, end - i - 1);
                length = end - i;
            }
            break;
        case Format::DollarBraces:
        case Format::DoubleBraces: {
            const bool dollar = format_ == Format::DollarBraces;
            const QString open = dollar ? QStringLiteral("${") : QStringLiteral("{{");
            const QString close = dollar ? QStringLiteral("}") : QStringLiteral("}}");
            if (QStringView(s_).mid(i).startsWith(open)) {
                const int end = int(s_.indexOf(close, i + open.size()));
                const QString inner = end < 0 ? QString() : s_.mid(i + open.size(), end - i - open.size()).trimmed();
                if (isName(inner) && !inner.contains(u'\n')) {
                    name = inner;
                    length = end + int(close.size()) - i;
                }
            }
            break;
        }
        case Format::Question:
            if (c == u'?') {
                name = QStringLiteral("?%1").arg(++questions_);
                length = 1;
            }
            break;
        }
        if (length) out_.append({name, i, length, inString, backslashes});
        return length;
    }

    // A ? where a value goes is a parameter; after a value, or joined to another
    // operator character, it's an operator (jsonb's ?, ?| and ?&, jsonpath's @?).
    int question(int i) {
        const QChar before = i > 0 ? s_[i - 1] : QChar();
        const QChar after = i + 1 < s_.size() ? s_[i + 1] : QChar();
        const bool joined = QStringLiteral("@#~!^&|-").contains(before) || QStringLiteral("|&#-").contains(after);
        if (valueBefore_ || joined) {
            valueBefore_ = false;
            return i + 1;
        }
        matchAt(i, false);
        valueBefore_ = true;
        return i + 1;
    }

    // Placeholders inside the '...' string lexAt found at start, looked for only with
    // inStrings. E'' takes backslash escapes; a match running past the closing quote
    // doesn't count.
    void scanString(int start, const sqlscript::Lex& lex) {
        const int quote = int(s_.indexOf(u'\'', start));
        const bool backslashes = quote > start && s_[quote - 1].toUpper() == u'E';
        const int limit = lex.closed ? lex.end - 1 : lex.end;
        int j = quote + 1;
        while (j < limit) {
            const QChar c = s_[j];
            if (backslashes && c == u'\\') {
                j += 2;
            } else if (c == u'\'') {
                j += 2;  // a doubled quote
            } else if (const int length = matchAt(j, true, backslashes)) {
                if (j + length > limit) {
                    out_.removeLast();
                    ++j;
                } else {
                    j += length;
                }
            } else {
                ++j;
            }
        }
    }

    const QString& s_;
    Format format_;
    bool inStrings_;
    bool valueBefore_ = false;
    QList<bool> subscripts_;  // open [ ]s, true for a subscript, where a colon splits a slice
    int questions_ = 0;
    QList<Placeholder> out_;
};

}  // namespace

QString example(Format format) {
    switch (format) {
    case Format::Colon: return QStringLiteral(":id");
    case Format::Percent: return QStringLiteral("%id%");
    case Format::Question: return QStringLiteral("?");
    case Format::DollarBraces: return QStringLiteral("${id}");
    case Format::Dollar: return QStringLiteral("$id");
    case Format::DoubleBraces: return QStringLiteral("{{id}}");
    }
    return {};
}

QList<Placeholder> find(const QString& sql, Format format, bool inStrings) {
    return Scanner(sql, format, inStrings).run();
}

QStringList names(const QList<Placeholder>& found) {
    QStringList out;
    for (const Placeholder& p : found)
        if (!out.contains(p.name)) out.append(p.name);
    return out;
}

QString valueOf(const QString& typed) {
    const QString text = typed.trimmed();
    if (text.compare(QLatin1String("NULL"), Qt::CaseInsensitive) == 0) return {};
    QString out = text;
    if (text.size() >= 2 && text.startsWith(u'\'') && text.endsWith(u'\''))
        out = text.mid(1, text.size() - 2).replace(QLatin1String("''"), QLatin1String("'"));
    if (out.isNull()) out = QStringLiteral("");  // empty, not NULL
    return out;
}

int Bound::toOriginal(int offset) const {
    int delta = 0;
    for (const Span& span : spans) {
        if (offset < span.boundStart) return offset - delta;
        if (offset < span.boundEnd) return span.start;
        delta = span.boundEnd - span.end;
    }
    return offset - delta;
}

namespace {

// A $1 of the statement's own, outside strings and comments.
bool hasOwnPositional(const QString& sql) {
    for (int i = 0; i < sql.size();) {
        const sqlscript::Lex lex = sqlscript::lexAt(sql, i);
        if (lex.kind != sqlscript::Lexeme::None) {
            i = lex.end;
        } else if (sqlscript::isNameChar(sql[i]) && sql[i] != u'$') {
            while (i < sql.size() && sqlscript::isNameChar(sql[i])) ++i;
        } else if (sql[i] == u'$' && i + 1 < sql.size() && sql[i + 1].isDigit()) {
            return true;
        } else {
            ++i;
        }
    }
    return false;
}

}  // namespace

Bound bind(const QString& sql, const QList<Placeholder>& found, const QHash<QString, QString>& typed) {
    Bound out;
    // The bound values take $1, $2, …; a $1 already there would get one of them.
    const bool binds = std::any_of(found.begin(), found.end(), [](const Placeholder& p) { return !p.inString; });
    if (binds && hasOwnPositional(sql)) {
        out.sql = sql;
        out.error = QObject::tr("This statement has $1-style parameters of its own beside query parameters. Use one kind.");
        return out;
    }
    QHash<QString, int> numbers;
    int at = 0;
    for (const Placeholder& p : found) {
        out.sql += QStringView(sql).mid(at, p.start - at);
        QString text;
        if (p.inString) {
            // Escaped for the string it sits in; a NULL there is empty.
            text = valueOf(typed.value(p.name));
            text.replace(QLatin1String("'"), QLatin1String("''"));
            if (p.backslashes) text.replace(QLatin1String("\\"), QLatin1String("\\\\"));
        } else {
            int number = numbers.value(p.name);
            if (!number) {
                out.params.append(valueOf(typed.value(p.name)));
                number = int(out.params.size());
                numbers.insert(p.name, number);
            }
            text = QStringLiteral("$%1").arg(number);
        }
        const int boundStart = int(out.sql.size());
        out.sql += text;
        out.spans.append({boundStart, int(out.sql.size()), p.start, p.start + p.length});
        at = p.start + p.length;
    }
    out.sql += QStringView(sql).mid(at);
    return out;
}

}  // namespace rowan::queryparams
