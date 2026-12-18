#pragma once

#include <QList>
#include <QMetaType>
#include <QString>

// Splits a script into statements without a server. Pure, so it tests alone.
namespace rowan {

struct SqlStatement {
    QString text;    // no trailing semicolon
    int offset = 0;  // where it starts in the script
    // With query parameters: text has $n where they were, params their values, and
    // written is the statement as typed, for history and the result.
    QList<QString> params;
    QString written;
};

namespace sqlscript {

// One piece Postgres reads as a unit: a comment, string, quoted name or dollar string.
enum class Lexeme { None, LineComment, BlockComment, String, QuotedName, DollarString };
struct Lex {
    Lexeme kind = Lexeme::None;
    int end = 0;          // past the closing quote, or the text's end when it never closes
    bool closed = true;   // false when the text ends first
};
// The piece starting at i, read the way the server reads it: block comments nest,
// E'' takes backslash escapes, and X'', B'', N'', U&'' and U&"" start at their prefix.
// backslashQuotes reads every string as E'', as standard_conforming_strings = off does.
// kind None and end i when nothing starts there.
Lex lexAt(const QString& s, int i, bool backslashQuotes = false);
// Letters, digits, _ and $: the characters that continue an unquoted name.
bool isNameChar(QChar c);

QList<SqlStatement> split(const QString& script);
// The statement the cursor sits in, or the nearest one before it.
int indexAt(const QList<SqlStatement>& statements, int position);
// Run Current's statement, as DataGrip picks it: the one the caret is in;
// on the line after its ; or on blank lines below it, that one; on the comments right
// above a statement, or its indent, the statement they belong to. statements come
// from split(script). -1 when there are none.
int indexAt(const QString& script, const QList<SqlStatement>& statements, int position);
QString firstKeyword(const QString& statement);
// "UPDATE orders" or "DELETE FROM orders" when the statement changes every row of
// a table because it has no WHERE; empty otherwise. WITH … UPDATE and EXPLAIN ANALYZE
// of one count too.
QString unfilteredWrite(const QString& statement);
// True when a statement only reads: SELECT, SHOW, VALUES, TABLE, EXPLAIN without
// ANALYZE (or with it, of a read), cursors, and session or transaction control. A read
// with a data-changing WITH, SELECT INTO and every other verb are writes, so protection
// asks when unsure.
//
// The text is read both with and without standard_conforming_strings, and only counts
// as a read when both readings agree. SELECT … FOR UPDATE/SHARE takes row locks but
// changes nothing, so it's a read. Functions are not looked into: SELECT nextval(…) or
// a function that writes reads as a SELECT; CALL, DO, COPY and
// EXECUTE are always writes.
bool isRead(const QString& statement);
// SELECT, EXPLAIN and SHOW, the ones Alert Mode 2 and Safe Mode 2 send without asking.
// A WITH, VALUES or TABLE query counts as the SELECT it is. EXPLAIN ANALYZE (or ANALYSE,
// or the option in parentheses) runs its statement, so it's plain only when that is.
// SELECT INTO and a WITH that deletes are asked about, and so is text holding more than
// one statement (isRead says the same of it).
bool isPlainQuery(const QString& statement);
// True when a statement would make a read-only session writable: SET (or set_config,
// or a DO block) touching default_transaction_read_only or transaction_read_only,
// and BEGIN, START TRANSACTION, SET TRANSACTION or SET SESSION CHARACTERISTICS with
// READ WRITE. A read-only connection refuses these before they're sent. It guards
// against accidents, not someone set on it: dynamic SQL that builds the name can't
// be seen from the text.
bool undoesReadOnly(const QString& statement);
// "Order Items" as "\"Order Items\"", always quoted so the name is kept exactly.
QString quoteIdent(const QString& name);
// 'it''s', for a value written into a statement that takes no parameters.
QString quoteLiteral(const QString& value);
// A result tab's name from a comment right above the statement at offset in
// script: "-- name: Recent orders" (or label:, tab:). Empty when there's none.
QString statementLabel(const QString& script, int offset);
// The statement with a LIMIT, when it's a SELECT that has none of its own (no
// LIMIT, FETCH, INTO or locking clause at the top level). Anything else, as is.
QString withRowLimit(const QString& statement, int limit);

}  // namespace sqlscript
}  // namespace rowan

Q_DECLARE_METATYPE(rowan::SqlStatement)
