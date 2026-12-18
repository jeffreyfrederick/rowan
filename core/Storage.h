#pragma once

#include <QString>

// Settings > Connections > Queries/History: one folder for saved queries (its Queries
// folder) and history (history.sqlite). Empty means the app's data folder.
namespace rowan::storage {

QString defaultFolder();
QString folder();  // the chosen one, or the default
QString queriesRoot();
QString historyPath();

// Points both there, moving what's in the old place along when the new one has none
// of its own. Returns the error, if any; nothing moves then.
QString moveTo(const QString& folder);

}  // namespace rowan::storage
