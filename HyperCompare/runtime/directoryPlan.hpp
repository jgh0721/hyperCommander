#pragma once
#include "directory.hpp"
#include "commonLibs/storage/writableStorage.hpp"
#include <QJsonObject>
#include <QSet>

namespace hc::compare
{
    struct DirectoryTransferScope
    {
        explicit DirectoryTransferScope(const QStringList& Paths, bool Sensitive = false);
        bool sensitive_ = false;
        bool Contains(const QString& FoldedPath) const;
        QSet<QString> selected_, parents_;
    };
    struct Request;
    struct Result;
    constexpr qsizetype directoryPlanLimit = 64 * 1024 * 1024;
    QJsonObject MakeDirectoryPlan(const Request& Input, const Result& Comparison, const Budget& Limits);
    QJsonObject MakeDirectoryTransferPlan(const Request& Input, const Result& Comparison, int Source, const QString& Path, const Budget& Limits);
    QJsonObject MakeDirectoryTransferPlan(const Request& Input, const Result& Comparison, int Source, const QStringList& Paths, const Budget& Limits);
    void SaveDirectoryPlan(const QJsonObject& Plan, const QString& Path, Result& Value, const Budget& Limits);
    void ExportDirectoryPlan(const Request& Input, Result& Value, const Budget& Limits);
    // Shared by export/apply. Rejects reparse ancestors and ambiguous native path syntax.
    QString CheckedDirectoryPath(const QString& Path);
    // Windows destinations must not collapse two source names into one file.
    void ValidateDirectoryNames(const QString &Output, const QStringList &Paths);
    bool DirectoryPathsOverlap(const QString& A, const QString& B);
    inline bool DirectoryCopyExtras(storage::CopyOptions Copy) { return Copy.metadata_ || Copy.acl_ || Copy.streams_; }
    QJsonObject DirectoryCopyEvidence(const storage::EntrySnapshot& Entry, const Budget& Limits, storage::CopyOptions Copy);
    QJsonObject DirectoryEntryEvidence(const storage::EntrySnapshot& Entry, const Budget& Limits, storage::CopyOptions Copy = {false, true, false, false});
    QByteArray DirectoryFileDigest(const storage::EntrySnapshot& Entry, const Budget& Limits);
}
