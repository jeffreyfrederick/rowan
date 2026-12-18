#pragma once

#include <QString>

// Help > Enable SSH & Bash Script Log: what SSH tunnels and
// password commands did, line by line, in a file in the app's data folder. Off by
// default. Never a password or what a command printed (that's the password).
namespace rowan::scriptlog {

bool enabled();
void setEnabled(bool on);
QString path();
// "SSH" or "Command", then the line. Any thread.
void write(const QString& source, const QString& text);

}  // namespace rowan::scriptlog
