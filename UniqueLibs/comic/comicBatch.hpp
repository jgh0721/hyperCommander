#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFinder.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTimer>
#include <stop_token>

namespace hc::comic
{
    // Files whose names tell the same work, in the order of their numbers.
    struct WorkFiles
    {
        QString title_, author_;
        QStringList files_;
        bool operator==(const WorkFiles&) const = default;
    };
    // Reads the names only. A file without a title of its own stands alone.
    QList<WorkFiles> GroupBooks(const QStringList& Paths);
    // The comic files of these files and folders. A ZIP, 7Z or RAR file counts when it holds pages.
    QStringList FindBooks(const QStringList& Paths, std::stop_token Stop = {}, const std::function<void(int Count)>& Found = {});
    // "CBZ 12개", "CBR 1개, CBZ 1개".
    QString FormatCounts(const QStringList& Files);

    struct SaveRow;
    // The works of a folder: they are looked up one after the other, and what is
    // certain is taken. Everything else waits for the user.
    class ComicBatch final : public QObject
    {
        Q_OBJECT
    public:
        // Check: the user has to look at it.
        enum class Verdict { Waiting, Certain, Check };
        struct Work
        {
            WorkFiles files_;
            std::shared_ptr<ComicSession> session_;
            ComicFinder* finder_ = nullptr;
            // Confirmed: the user accepted the candidate. Picked: it is saved.
            bool started_ = false, confirmed_ = false, picked_ = false, settled_ = false, saved_ = false;
        };
        ComicBatch(ComicHost* Host, ComicSettings Settings, QObject* Parent = nullptr);
        ~ComicBatch() override;
        // Files and folders. They are read away from the forms.
        void Open(const QStringList& Paths);
        // Reads the folders and names again. Confirmed works stay as they are.
        void Regroup();
        const QStringList& Source() const { return source_; }
        bool Scanning() const { return scanning_; }
        int Scanned() const { return scanned_; }
        int Files() const;
        int Count() const { return int(works_.size()); }
        const Work& At(int Index) const { return *works_[std::size_t(Index)]; }
        Verdict Of(int Index) const;
        // "확실 100%", "후보 2개가 비슷함", "이름 확인 필요".
        QString State(int Index) const;
        // "한여울 · 1–12권 · CBZ 12개".
        QString Detail(int Index) const;
        void Pick(int Index, bool On);
        // The candidate of the user, or the best one.
        bool Confirm(int Index);
        // Another title and author for the names of its files.
        void Rename(int Index, const QString& Title, const QString& Author);
        QList<int> Picked() const;
        const ComicSettings& Settings() const { return settings_; }
        // Changes how the picked works are saved, and fills their values again.
        void Adjust(const std::function<void(ComicSettings&)>& Change);
        // After a save or its undo.
        void Saved(const QList<SaveRow>& Rows);
        // A key was entered: the works without an answer are looked up again.
        void Retry();
        // Works the user accepted and which are not saved.
        int Unsaved() const;
        // Covers which are still loaded for the picked works.
        int Loading() const;
    signals:
        void reset();
        void scanned(int Count);
        void changed(int Index);
        // The user wants to choose this work on the site.
        void browserRequested(int Index, const QString& Query, const QUrl& Page, bool Direct);
    private:
        void show(const QList<WorkFiles>& Found);
        void add(WorkFiles Files);
        void advance();
        void settle(Work& One);
        ComicHost* host_;
        ComicSettings settings_;
        QStringList source_;
        std::vector<std::unique_ptr<Work>> works_;
        std::stop_source stop_;
        std::uint64_t run_ = 0;
        bool scanning_ = false;
        int scanned_ = 0;
        QTimer next_;
    };

    // One file of a save with several works.
    struct SaveRow
    {
        // What happens to the file.
        enum class What { New, Fill, Replace, Convert, Beside, Skip };
        // Passed: over, but whether it worked is known only with the result of the job.
        enum class State { Waiting, Saving, Passed, Done, Failed, Undone };
        std::shared_ptr<ComicSession> session_;
        QString path_;
        What what_ = What::Skip;
        // Why it is left out.
        QString reason_;
        int count_ = 0;
        // Bytes which are written again.
        qint64 size_ = 0;
        bool picked_ = true;
        State state_ = State::Waiting;
        std::optional<storage::Error> error_;
        bool Wanted() const { return picked_ && what_ != What::Skip; }
    };
    QString WhatText(SaveRow::What What);
    // "저장됨 · 15개 항목", "CBR에서 바꿈 · 원본 유지".
    QString StateText(const SaveRow& Row);
    QList<SaveRow> PlanRows(const ComicBatch& Batch);
    // The space the largest file needs while it is written.
    qint64 NeededSpace(const QList<SaveRow>& Rows);

    // Saves the files of several works in one job. After a stop the rest can be saved later.
    class ComicSaveRun final : public QObject
    {
        Q_OBJECT
    public:
        ComicSaveRun(ComicHost* Host, QList<SaveRow> Rows, int KeepDays, QObject* Parent = nullptr);
        const QList<SaveRow>& Rows() const { return rows_; }
        bool Running() const { return !job_.empty(); }
        bool Undoing() const { return Running() && undoing_; }
        // Everything which waits or failed.
        bool Start();
        void Stop();
        // Brings back what the finished saves changed.
        bool Undo();
        bool CanUndo() const;
        int Done() const;
        int Failed() const;
        // Files which were not reached.
        int Left() const;
        // Of the running job.
        QString Current() const { return current_; }
        int Position() const { return position_; }
        int Total() const { return int(order_.size()); }
        std::uint64_t BytesDone() const { return bytes_; }
        std::uint64_t BytesTotal() const { return total_; }
    signals:
        void changed();
        void finished();
    private:
        void poll();
        void finish(const operations::JobResult& Result);
        void undone(const operations::JobResult& Result);
        ComicHost* host_;
        QList<SaveRow> rows_;
        int keepDays_;
        // Rows of the running job, and the runs which can be undone.
        QList<int> order_;
        QStringList runs_;
        std::string job_;
        bool undoing_ = false;
        QString current_;
        int position_ = 0, passed_ = 0;
        std::uint64_t bytes_ = 0, total_ = 0, failed_ = 0;
        QTimer watch_;
    };
}
