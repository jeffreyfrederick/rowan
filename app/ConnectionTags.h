#pragma once

#include <QList>
#include <QString>

#include "Types.h"

// Tags a connection can wear: Local, Development, Testing, Staging, Production,
// then the user's own. Built-in ones can be recolored or removed;
// the user's can be removed too. Each brings a color and a Safe Mode level (and read-only, for a tag
// made that way), which the connection form fills in when the tag is picked and
// the user can still change.
namespace connectiontags {

struct Tag {
    QString name;
    QString color;  // a Theme tag name like "red"; empty for none
    rowan::SafeMode safeMode = rowan::SafeMode::Silent;
    bool readOnly = false;
    bool builtIn = false;
};

QList<Tag> builtIn();
// Built-in ones first, then the user's, in the order they were added.
QList<Tag> all();
// Case-insensitive; empty when there's no such tag.
Tag find(const QString& name);
// Adds or updates one of the user's tags. A built-in name changes nothing.
void save(const Tag& tag);
void remove(const QString& name);  // a built-in one is hidden, and comes back with restoreBuiltIns
// A built-in tag's color, set or back to its own; a user's tag is saved with the new one.
void setColor(const QString& name, const QString& color);
QString defaultColor(const QString& name);  // a built-in one's own; empty for the user's
void restoreBuiltIns();                     // every built-in tag back, in its own color

// "Alert Mode 2" and what it does, in a few words.
QString safeModeTitle(rowan::SafeMode mode);
QString safeModeHint(rowan::SafeMode mode);
QString safeModeIcon(rowan::SafeMode mode);  // the toolbar button's: open lock, alert shield, lock

}  // namespace connectiontags
