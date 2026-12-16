#pragma once
#include "commonLibs/operations/fileOperation.hpp"
#include <QJsonObject>
#include <QStringList>

namespace hc::meta
{
    struct CompanionInput
    {
        QString path_, target_;
        bool directory_ = false;
        int index_ = -1;
    };
    struct CompanionMember
    {
        QString path_, target_, suffix_;
        bool appended_ = false;
        int selected_ = -1;
        QList<int> prerequisites_;
        QByteArray identity_;
    };
    struct CompanionGroup
    {
        CompanionInput primary_;
        QList<CompanionMember> members_;
        bool conflict_ = false, skip_ = false;
    };
    struct CompanionPlan
    {
        QList<CompanionGroup> groups_;
        QStringList warnings_;
        int count_ = 0, conflicts_ = 0, folders_ = 0;
        bool empty() const { return !count_ && warnings_.isEmpty(); }
    };
    enum class CompanionConflict { Number, Skip, Replace };
    class CompanionPlanner
    {
    public:
        static bool NeedsScan(const operations::FileOperationRequest& Request);
        static bool Enabled(const QJsonObject& Options, operations::FileOperation Operation);
        static CompanionPlan Plan(const QList<CompanionInput>& Selection, operations::FileOperation Operation,
            const QJsonObject& Options = {});
        static bool Reserve(CompanionPlan& Plan, CompanionConflict Policy, bool Rename);
        static storage::Result<std::vector<operations::OperationSource>> Sources(
            const operations::FileOperationRequest& Request, const storage::OperationContext& Context);
        static QList<CompanionInput> Inputs(const operations::FileOperationRequest& Request,
            const std::vector<operations::OperationSource>& Sources);
    };
}
