#pragma once

#include <QString>

#include <functional>

class QObject;

// Connection passwords in the OS keychain. Callbacks arrive on the calling thread.
namespace rowan::secrets {

using Done = std::function<void(bool ok, const QString& error)>;
using Loaded = std::function<void(const QString& password, const QString& error)>;

void write(const QString& profileId, const QString& password, Done done);
void read(const QString& profileId, Loaded loaded);
void remove(const QString& profileId, Done done);

}  // namespace rowan::secrets
