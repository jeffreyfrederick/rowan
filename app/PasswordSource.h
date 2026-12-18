#pragma once

#include <functional>

#include "Types.h"

class QObject;

// A password from a command's output, for connections that sign in with short-lived
// tokens (like aws rds generate-db-auth-token). The command runs in the shell, off
// the UI thread's way; its first line of output is the password.
namespace passwordsource {

inline constexpr int kTimeoutMs = 20000;

// Runs params.profile.passwordCommand when the profile uses one, then calls done
// with the password filled in, or with the error. Other modes come straight back.
void resolve(rowan::ConnectParams params, QObject* context,
             std::function<void(const rowan::ConnectParams& params, const QString& error)> done);

// A password command and bootstrap SQL run on connect. Ones that came from an imported
// file or a shared connection source, written by someone else, run only after this
// computer's user has seen them and said yes; the yes holds until the text changes.
bool hasCommands(const rowan::ConnectionProfile& profile);
bool needsApproval(const rowan::ConnectionProfile& profile);
void approve(const rowan::ConnectionProfile& profile);  // also what saving it from the form does
void markImported(const QString& profileId);            // its commands came from a file
QString describeCommands(const rowan::ConnectionProfile& profile);  // what the question shows

}  // namespace passwordsource
