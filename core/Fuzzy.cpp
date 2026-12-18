#include "Fuzzy.h"

#include <QString>

#include <algorithm>
#include <climits>
#include <vector>

namespace rowan {
namespace {

constexpr int kNone = INT_MIN / 4;
constexpr int kMatch = 16;
constexpr int kWordStart = 24;
constexpr int kConsecutive = 16;
constexpr int kGap = 1;          // per skipped character between matches
constexpr int kLeadingGap = 1;   // per character before the first match

bool isWordStart(QStringView text, int j) {
    if (j == 0) return true;
    const QChar previous = text[j - 1];
    const QChar current = text[j];
    if (!previous.isLetterOrNumber()) return true;
    return previous.isLower() && current.isUpper();  // camelCase
}

}  // namespace

std::optional<FuzzyMatch> fuzzyMatch(QStringView pattern, QStringView text) {
    const int m = int(pattern.size());
    const int n = int(text.size());
    if (m == 0) return FuzzyMatch{};
    if (m > n) return std::nullopt;

    const QString p = pattern.toString().toCaseFolded();
    const QString t = text.toString().toCaseFolded();
    if (t.size() != n || p.size() != m) return std::nullopt;  // folding changed lengths; rare, skip

    std::vector<int> bonus(n);
    for (int j = 0; j < n; ++j) bonus[j] = kMatch + (isWordStart(text, j) ? kWordStart : 0);

    // best[i][j]: pattern[0..i] placed with i at or before j. last[i][j]: with i exactly at j.
    std::vector<int> best(size_t(m) * n, kNone);
    std::vector<int> last(size_t(m) * n, kNone);
    const auto at = [n](int i, int j) { return size_t(i) * n + j; };

    for (int i = 0; i < m; ++i) {
        int running = kNone;
        const int gap = i == m - 1 ? 0 : kGap;  // trailing text doesn't count against
        for (int j = 0; j < n; ++j) {
            int here = kNone;
            if (t[j] == p[i]) {
                if (i == 0) {
                    here = bonus[j] - j * kLeadingGap;
                } else if (j > 0) {
                    const int skip = best[at(i - 1, j - 1)];
                    const int run = last[at(i - 1, j - 1)];
                    here = std::max(skip > kNone ? skip + bonus[j] : kNone,
                                    run > kNone ? run + bonus[j] + kConsecutive : kNone);
                }
            }
            last[at(i, j)] = here;
            running = std::max(here, running > kNone ? running - gap : kNone);
            best[at(i, j)] = running;
        }
    }

    const int score = best[at(m - 1, n - 1)];
    if (score <= kNone) return std::nullopt;

    FuzzyMatch out;
    out.score = score;
    out.positions.resize(m);
    bool mustMatch = false;
    int j = n - 1;
    for (int i = m - 1; i >= 0; --i) {
        for (; j >= 0; --j) {
            const int here = last[at(i, j)];
            if (here <= kNone || (!mustMatch && here != best[at(i, j)])) continue;
            // Took the run from the previous character, so it sits right before.
            mustMatch = i > 0 && j > 0 && last[at(i - 1, j - 1)] > kNone &&
                        here == last[at(i - 1, j - 1)] + bonus[j] + kConsecutive;
            out.positions[i] = j--;
            break;
        }
    }
    return out;
}

}  // namespace rowan
