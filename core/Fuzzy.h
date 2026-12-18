#pragma once

#include <QList>
#include <QStringView>

#include <optional>

namespace rowan {

struct FuzzyMatch {
    int score = 0;
    QList<int> positions;  // where each pattern character landed in the text
};

// Case-insensitive subsequence match, scored the way fzy does: characters at word
// starts and in runs count most, gaps cost a little. "ordli" finds order_lines.
std::optional<FuzzyMatch> fuzzyMatch(QStringView pattern, QStringView text);

}  // namespace rowan
