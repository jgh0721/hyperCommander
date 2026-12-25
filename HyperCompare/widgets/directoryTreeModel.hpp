#pragma once
#include <QAbstractItemModel>
#include <QSortFilterProxyModel>
#include "runtime/directory.hpp"
#include <QJsonObject>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QStyle>
#include <memory>
#include <vector>
#include <set>

namespace hc::compare
{
    inline int DirectoryMutableSides(const DirectoryRow& Entry)
    {
        int Sides = 0;
        for (int Side = 0; Side < 3; ++Side)
            if (Entry.sides_[Side].present_ && !Entry.sides_[Side].reparse_) Sides |= 1 << Side;
        return Sides;
    }
    class DirectoryTreeModel final : public QAbstractItemModel
    {
    public:
        enum { VisibleRole = Qt::UserRole + 1, PathRole, EntryRole, MutableSidesRole };
        explicit DirectoryTreeModel(QObject* Parent = nullptr) : QAbstractItemModel(Parent) {}
        // Preserve distinct SFTP names during both discovery and final sorting.
        void SetCaseSensitive(bool Value) { sensitive_ = Value; }
        void SetEntries(DirectoryEntries Entries);
        DirectoryEntries Entries() const { return entries_; }
        void ApplyProgress(const DirectoryProgress& Progress);
        void FinishProgress(const DirectoryEntries* Sorted = nullptr);
        bool AwaitingChildren(const QModelIndex& Index) const;
        bool hasChildren(const QModelIndex& Parent = {}) const override;
        void SetMetadata(bool Value) { metadata_ = Value; }
        int Pending() const { return root_.issues_[2]; }
        int Conflicts() const { return root_.issues_[1]; }
        int Errors() const { return root_.issues_[0]; }
        int Differences() const { return root_.issues_[1] + root_.issues_[3]; }
        void SetFilter(const QString& Query, int Status);
        QModelIndex index(int Row, int Column, const QModelIndex& Parent = {}) const override;
        QModelIndex parent(const QModelIndex& Child) const override;
        int rowCount(const QModelIndex& Parent = {}) const override;
        int columnCount(const QModelIndex& = {}) const override { return 9; }
        QVariant data(const QModelIndex& Index, int Role = Qt::DisplayRole) const override;
        QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override;
        QJsonObject Entry(const QModelIndex& Index) const;
        QModelIndex ForEntry(int Row) const;
        QModelIndex ForPath(const QString& Path) const { return indexFor(paths_.value(keyFor(Path))); }
        QModelIndex NextDifference(const QModelIndex& Current, int Direction) const;
        int VisibleEntries() const { return visibleEntries_; }
    private:
        bool sensitive_ = false;
        QString keyFor(const QString &Path) const { return sensitive_ ? Path : Path.toCaseFolded(); }
        struct Node
        {
            QString path_;
            Node* parent_ = nullptr;
            std::vector<Node*> children_;
            int matchedCount_ = 0;
            int row_ = 0, entry_ = -1, order_ = -1;
            bool visible_ = true, matched_ = true, different_ = false, folder_ = false;
            // Counts include this node and descendants: error, conflict, pending, difference.
            std::array<int, 4> issues_{};
        };
        Node* node(const QModelIndex& Index) const;
        QModelIndex indexFor(const Node* Item) const;
        QHash<QString, Node*> paths_;
        Node root_;
        std::vector<std::unique_ptr<Node>> nodes_;
        std::vector<Node*> order_, entriesToNodes_;
        std::set<int> differences_;
        DirectoryEntries entries_;
        int visibleEntries_ = 0;
        bool streaming_ = false, metadata_ = false;
        QString query_;
        int filterStatus_ = 0;
        mutable QPointer<QStyle> iconStyle_;
        mutable qint64 iconPalette_ = 0;
        mutable QIcon fileIcon_;
    };
    class DirectoryTreeFilter final : public QSortFilterProxyModel
    {
    public:
        explicit DirectoryTreeFilter(QObject* Parent) : QSortFilterProxyModel(Parent) { setFilterRole(DirectoryTreeModel::VisibleRole); }
        void SetQuery(const QString& Query, int Status);
        bool hasChildren(const QModelIndex& Parent = {}) const override;
    protected:
        bool filterAcceptsRow(int Row, const QModelIndex& Parent) const override;
    };
}
