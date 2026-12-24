#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicStore.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/jobScheduler.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>

namespace hc::comic
{
    // One saved book, written before the book changes. The state follows later, so
    // a record without one can describe a save which did not happen.
    struct HistoryRecord
    {
        enum class State { Prepared, Done, Failed, Undone };
        int sequence_ = 0;
        QString path_;
        bool sidecar_ = false;
        // Empty bytes and no entry: the book had no ComicInfo.xml.
        QString beforeEntry_;
        QByteArray before_;
        // SHA-256 of the new ComicInfo.xml, empty when it was taken out.
        QByteArray after_;
        QString cover_;
        QByteArray coverHash_;
        // The CBZ made from a RAR book. The book itself did not change.
        QString created_;
        qint64 time_ = 0;
        State state_ = State::Prepared;
    };
    // Previous ComicInfo.xml files, one file per save. Used from one job at a time.
    class ComicHistory final
    {
    public:
        explicit ComicHistory(QString Directory) : directory_(std::move(Directory)) {}
        static QString NewRun();
        bool Append(const QString& Run, const HistoryRecord& Record) const;
        bool Mark(const QString& Run, int Sequence, HistoryRecord::State State) const;
        // By sequence. Damaged lines are left out.
        QList<HistoryRecord> Read(const QString& Run) const;
        // Latest first.
        QStringList Runs() const;
        // The last run which saved one of these books, and its records of them.
        std::pair<QString, QList<HistoryRecord>> Latest(const QStringList& Paths) const;
        // Removes runs older than Days. Zero keeps everything.
        void Expire(int Days, const QDateTime& Now = QDateTime::currentDateTimeUtc()) const;
    private:
        QString file(const QString& Run) const;
        bool append(const QString& Run, const QByteArray& Line) const;
        QString directory_;
    };

    struct SaveRequest
    {
        QList<BookEdit> edits_;
        QString history_;
        QString run_ = ComicHistory::NewRun();
        int keepDays_ = 30;
        std::shared_ptr<plugins::IArchiveBackend> backend_;
    };
    // The outcome of every book is separate; one failure does not stop the others.
    // Item names are native paths. The error code tells why a book was not saved.
    storage::Result<operations::PreparedJob> PrepareComicSave(SaveRequest Request, storage::OperationContext Context = {});
    struct UndoRequest
    {
        QString history_, run_;
        // Empty: every saved book of the run.
        QList<int> sequences_;
        std::shared_ptr<plugins::IArchiveBackend> backend_;
    };
    // Books whose ComicInfo.xml changed after the save stay as they are ("comic-info-changed").
    storage::Result<operations::PreparedJob> PrepareComicUndo(UndoRequest Request, storage::OperationContext Context = {});
}
