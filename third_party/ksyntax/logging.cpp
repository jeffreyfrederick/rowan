#include "ksyntaxhighlighting_logging.h"

namespace KSyntaxHighlighting {
Q_LOGGING_CATEGORY(Log, "kf.syntaxhighlighting", QtWarningMsg)
}

// Upstream initializes its bundled themes resource, which this build leaves out.
int qInitResources_theme_data() { return 1; }
