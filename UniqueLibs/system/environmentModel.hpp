#pragma once
#include "environmentSnapshot.hpp"
#include "commonLibs/system/environmentAnalysis.hpp"
#include <QAbstractItemModel>
#include <QSet>

namespace hc::environment {
enum class EnvironmentViewScope { User, System, Effective, Host, Process, Profile, History };
class EnvironmentModel final : public QAbstractItemModel
{
    Q_OBJECT
public:
    enum Role { IdRole = Qt::UserRole + 610, GridSortRole, ProblemRole, NameRole, EntryRole, ScopeRole, MaskedRole };
    struct Row {
        // check_ 은 폴더 목록에서 확인할 것, comparison_ 은 다른 환경과의 차이다. 둘은 같은 열에 보인다.
        QString id_, name_, text_, description_, check_, comparison_;
        std::optional<Value> value_;
        std::optional<int> entry_;
        std::vector<Row> children_;
        bool masked_ = false, problem_ = false;
    };
    explicit EnvironmentModel(QObject* Parent = nullptr);
    void SetSnapshot(const EnvironmentSnapshot& Snapshot, EnvironmentViewScope Scope, const ValueMap& Other = {}, bool Expanded = false);
    void Clear();
    void SetMaskExceptions(QSet<QString> Names) { maskExceptions_ = std::move(Names); }
    void SetDescriptions(const QHash<QString, QString>& Descriptions);
    void SetProblems(const std::vector<PathEntry>& Entries, const std::wstring& Name = L"Path");
    const Row* Item(const QModelIndex& Index) const;
    QModelIndex Find(const QString& Id) const;
    QModelIndex index(int Row, int Column, const QModelIndex& Parent = {}) const override;
    QModelIndex parent(const QModelIndex& Index) const override;
    int rowCount(const QModelIndex& Parent = {}) const override;
    int columnCount(const QModelIndex& = {}) const override { return 4; }
    QVariant data(const QModelIndex& Index, int Role = Qt::DisplayRole) const override;
    QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override;
    Qt::ItemFlags flags(const QModelIndex& Index) const override;
    static bool ListVariable(const std::wstring& Name);
    // 값 열의 글꼴과 확인할 것이 있는 줄의 그림. 이 라이브러리는 화면 모듈을 쓰지 않으므로 보는 쪽이 정해 넣는다.
    void SetAppearance(QVariant ValueFont, QVariant CheckIcon) { valueFont_ = std::move(ValueFont); checkIcon_ = std::move(CheckIcon); }
private:
    QVariant valueFont_, checkIcon_;
    std::vector<Row> rows_;
    QHash<QString, QString> descriptions_;
    QSet<QString> maskExceptions_;
    EnvironmentViewScope scope_ = EnvironmentViewScope::User;
};
}
