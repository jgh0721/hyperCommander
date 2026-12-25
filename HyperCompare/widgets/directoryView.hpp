#pragma once
#include "runtime/session.hpp"
#include <QAbstractTableModel>
#include <QSortFilterProxyModel>
#include <QWidget>
#include <QFutureWatcher>
#include <functional>

class QTableView;
class QTreeView;
class QAction;
class QAbstractItemView;
class QSplitter;
class QComboBox;
class QLabel;
class QShortcut;
class QPushButton;
namespace hc::compare
{
    class DirectoryTreeModel;
    class DirectoryTreeFilter;
    bool DirectoryEntryMatches(const QJsonObject& Entry, const QString& Query, int Status);
    bool DirectoryEntryMatches(const DirectoryRow& Entry, const QString& Query, int Status);
    QString DirectoryStatusName(const QString& Status);
    class DirectoryModel final : public QAbstractTableModel
    {
    public:
        explicit DirectoryModel(QObject* Parent = nullptr) : QAbstractTableModel(Parent) {}
        void SetEntries(DirectoryEntries Entries);
        int rowCount(const QModelIndex& Parent = {}) const override;
        int columnCount(const QModelIndex& Parent = {}) const override;
        QVariant data(const QModelIndex& Index, int Role = Qt::DisplayRole) const override;
        QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override;
        QJsonObject Entry(int Row) const;
        bool Matches(int Row, const QString& Query, int Status) const { return DirectoryEntryMatches(entries_.at(Row), Query, Status); }
    private:
        DirectoryEntries entries_;
    };
    class DirectoryFilter final : public QSortFilterProxyModel
    {
    public:
        explicit DirectoryFilter(QObject* Parent) : QSortFilterProxyModel(Parent) {}
        void SetQuery(QString Query, int Status);
    protected:
        bool filterAcceptsRow(int Row, const QModelIndex& Parent) const override;
    private:
        QString query_;
        int status_ = 0;
    };
    class DirectoryView final : public QWidget
    {
    public:
        explicit DirectoryView(QWidget* Parent = nullptr);
        ~DirectoryView() override;
        void RenameCurrent(int Side, const QString& Name);
        int Differences() const;
        int Conflicts() const;
        bool Streaming() const { return streaming_; }
        bool Busy() const { return working_; }
        void Cancel() { canceled_->store(true); }
        const Result& LastMutation() const { return mutation_; }
        std::function<void()> activityChanged_;
        void SetComparison(const Request& Input, const Result& Value);
        QJsonObject Position() const;
        void RememberPosition() { pendingPosition_ = Position(); }
        void RestorePosition(QJsonObject Position);
        void BeginComparison(const Request& Input);
        void ApplyProgress(const DirectoryProgress& Progress);
        void EndProgress(bool PreserveRows = true);
        void SetListFont(const QFont& Font);
        bool NavigateDifference(int Direction, bool FilesOnly = false);
        void OpenCurrent();
        std::function<void(Request)> open_;
        std::function<void(QString)> levelChanged_;
    private:
        int activeSides() const { return request_.file3_.isEmpty() ? 2 : 3; }
        void promptRename(int Side);
        void promptDelete(int Side);
        void renameItems(int Side, QList<std::pair<QString, QString>> Names);
        void startMutation(const QString& Label, std::function<Result(const Budget&)> Work);
        bool canMutate() const;
        int selectedSides() const;
        QList<QJsonObject> selectedItems(int Side) const;
        void installFileCommands(QAbstractItemView* View, int Side);
        void updateSelection();
        void pickFile(int Side, const QModelIndex& Index);
        QJsonObject pendingPosition_;
        void clearPicks();
        void restorePicks();
        void updatePicks();
        QString pickedPath(int Side, const QModelIndex& Source) const;
        void updateRoots();
        QJsonObject currentEntry() const;
        void selectTree(const QModelIndex& Index);
        void switchView(bool Tree);
        DirectoryTreeModel* treeModel_ = nullptr;
        DirectoryTreeFilter* treeFilter_ = nullptr;
        QTreeView* trees_[3]{};
        QLabel* treeRoots_[3]{};
        QSplitter* treeBox_ = nullptr;
        QComboBox* viewMode_ = nullptr;
        QComboBox* pair_ = nullptr;
        QSet<QString> expandedPaths_;
        bool treeMode_ = true, syncing_ = false, streaming_ = false, listDeferred_ = false;
        DirectoryModel* model_ = nullptr;
        DirectoryFilter* filter_ = nullptr;
        QTableView* table_ = nullptr;
        QLabel* roots_ = nullptr;
        QLabel* summary_ = nullptr;
        QLabel* remoteStats_ = nullptr;
        QLabel* remoteDots_[3]{};
        QLabel* remoteStates_[3]{};
        QString remoteNotice_;
        // File payload and successful remote digests only.
        void updateRemoteStats(quint64 Hashes, quint64 Received);
        QString savedPath_;
        QStringList savedSelection_;
        QSet<QString> savedExpansion_;
        bool filtering_ = false, validatedStream_ = false;
        int savedScroll_ = 0;
        QPushButton* priority_ = nullptr;
        QPushButton* openButton_ = nullptr;
        QShortcut* clearPicksKey_ = nullptr;
        bool picking_ = false;
        QPersistentModelIndex picks_[3];
        QAction* renameActions_[3]{};
        QAction* deleteActions_[3]{};
        QFutureWatcher<Result> mutationWatcher_;
        std::shared_ptr<std::atomic_bool> canceled_ = std::make_shared<std::atomic_bool>(false);
        QString mutationLabel_;
        bool working_ = false;
        QString mutationNotice_;
        Result mutation_;
        Request request_;
        Result comparison_;
    };
}
