#pragma once

#include <QString>

#include "Types.h"
#include "uikit/Theme.h"

// How the status pill shows a connection's encryption. The padlock is only ever
// about this: closed and quiet when the server's certificate and host name were
// both checked (verify-full), closed in warning when encrypted but unchecked,
// open in danger when plain text crosses the network, and nothing locally.
struct SecurityCue {
    QString icon;  // empty shows no icon
    uikit::Token token = uikit::Token::TextSecondary;
    QString text;    // e.g. "TLS 1.3 · certificate verified"
    QString reason;  // why it warns, in a sentence; empty when it doesn't
    bool warning = false;
    // The text and the reason, for a tooltip or a screen reader.
    QString description() const { return reason.isEmpty() ? text : text + QLatin1Char('\n') + reason; }
};

SecurityCue securityCue(const rowan::ServerInfo& info, const QString& host);

// A failed connect in one plain line, with libpq's own words kept as details.
// libpq repeats itself when sslmode=prefer retries without TLS; details say it once.
struct ConnectError {
    QString summary;
    QString details;  // every distinct line, as sent; empty when the summary says it all
};

ConnectError explainConnectError(const QString& error, const QString& host, int port);
