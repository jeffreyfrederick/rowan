#pragma once

#include <QString>

#include <functional>

class ConfirmSheet;
class QObject;

namespace hostkey {

// An SSH error for a host seen for the first time asks, as ssh does, whether to
// trust the key it offered, showing its fingerprint. retry runs once the key is
// kept; declined gets a reason to show when it isn't. False for any other error.
//
// Several workspaces on one host ask one question: given asOf, from answered()
// when the error came, an answer given since about the same key is followed
// without asking, Trust by retrying and Cancel by declining.
bool askToTrust(ConfirmSheet* confirm, const QString& error, std::function<void()> retry,
                std::function<void(const QString& reason)> declined = {}, int asOf = -1);
// How many answers have been given so far, for asOf.
int answered();
// As answered, noting the error's key, so its answer is found after a trust.
int raised(const QString& error);
// Whether an answer given since asOf settles this error's question.
bool follows(const QString& error, int asOf);
// Calls then, later on context's thread, after each answer.
void onAnswer(QObject* context, std::function<void()> then);

// A known host whose key changed gets a warning instead: its new fingerprint, and
// Replace Key and Connect in the danger style when the old key is Rowan's to replace,
// or only OK, saying where to remove it, when it's in the user's own known_hosts.

// A path for running text: it wraps at its separators, never right after the
// drive's colon, where "C:" alone at a line's end reads as a stray word.
QString wrappingPath(const QString& path);
// The same for every Windows path in a message, like an SSH error's.
QString wrappingPaths(const QString& text);

// The question's text, for tests.
QString question(const QString& error);
// Whether askToTrust has something to ask about this error.
bool asks(const QString& error);

// SSH and tunnel errors lead with one plain line and keep the library's words
// after it: that line alone, for showing with the rest a hover or click away.
// Other errors come back whole.
QString brief(const QString& error);
bool hasDetails(const QString& error);

}  // namespace hostkey
