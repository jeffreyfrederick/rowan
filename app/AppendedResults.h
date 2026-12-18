#pragma once

#include <QScrollArea>

class QAbstractItemModel;
class QTableView;
class QVBoxLayout;

// Every statement of a run, one after another in a single tab: its name, what it
// did, and its rows. For "Append All Results in One Tab", and for runs of more
// than a hundred statements, where a tab each would be too many.
class AppendedResults : public QScrollArea {
    Q_OBJECT
public:
    explicit AppendedResults(QWidget* parent = nullptr);

    void clear();
    // model may be null for a statement without rows; error is set for one that failed.
    void addBlock(const QString& title, const QString& sql, const QString& outcome, QAbstractItemModel* model,
                  const QString& error = {});
    int blockCount() const { return int(blocks_.size()); }
    QTableView* tableAt(int block) const;    // null for a block without rows
    QString outcomeAt(int block) const;

private:
    struct Block {
        QWidget* widget = nullptr;
        QTableView* table = nullptr;
        QString outcome;
    };
    QWidget* body_;
    QVBoxLayout* layout_;
    QList<Block> blocks_;
};
