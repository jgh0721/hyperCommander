#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicJob.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

// Books made for the comic tests.
namespace comicFixture
{
    using namespace hc::comic;
    using namespace hc::operations;
    using namespace hc::storage;
    using hc::plugins::ArchiveUpdate;

    inline QByteArray bytesOf(const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("<missing>"); }
    inline bool put(const QString& Path, const QByteArray& Bytes) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size(); }
    inline QByteArray noise(int Size, quint32 State)
    {
        QByteArray Out(Size, Qt::Uninitialized);
        for (auto& Byte : Out) { State = State * 1664525u + 1013904223u; Byte = char(State >> 24); }
        return Out;
    }
    inline QByteArray sample(const QString& Series = "별빛 서점의 고양이") { ComicInfo Info; Info.Set(Field::Series, Series); Info.SetInteger(Field::Volume, 1); return Info.ToXml(); }
    // A book of three pages and a text file. Format decides the container, the path its extension.
    inline QString makeBook(const QString& Folder, const QString& Name, const QString& Format, const QByteArray& Info = {}, const QString& InfoName = InfoFileName)
    {
        QTemporaryDir Input; ArchiveUpdate Create;
        const auto Add = [&](const QString& Entry, const QByteArray& Bytes) { put(Input.filePath(Entry), Bytes); Create.add_.push_back(Entry.toStdString()); };
        Add("001.jpg", noise(40000, 1)); Add("002.jpg", noise(41000, 2)); Add("010.jpg", noise(42000, 3)); Add("readme.txt", "note");
        if (!Info.isEmpty()) Add(InfoName, Info);
        const auto Made = QDir(Folder).filePath("make." + Format), Path = QDir(Folder).filePath(Name);
        Create.archive_ = Made.toStdString(); Create.inputDirectory_ = Input.path().toStdString(); Create.creation_ = hc::plugins::ArchiveCreationOptions{5, false};
        const auto Done = MakeBookBackend()->Update(Create, {});
        if (!Done.HasValue()) { qWarning() << Done.Failure().code_.c_str(); return {}; }
        return QFile::rename(Made, Path) ? Path : QString{};
    }
    // Name -> CRC and packed size of everything except ComicInfo.xml.
    inline QMap<QString, QPair<quint32, quint64>> pagesOf(const QString& Path)
    {
        QMap<QString, QPair<quint32, quint64>> Out; auto Listing = MakeBookBackend()->Enumerate(Path.toStdString(), true, {});
        if (!Listing.HasValue()) return Out;
        for (;;)
        {
            auto Page = Listing.Value()->Next(64, {}); if (!Page.HasValue()) return {};
            for (const auto& Entry : Page.Value().entries_)
                if (const auto Name = QString::fromStdString(Entry.name_); Name.compare(InfoFileName, Qt::CaseInsensitive)) Out.insert(Name, {Entry.crc_, Entry.packedSize_});
            if (Page.Value().end_) return Out;
        }
    }
    inline BookEdit editOf(const Book& Now, std::optional<QByteArray> After)
    {
        BookEdit Edit; Edit.path_ = Now.path_; Edit.revision_ = Now.revision_; Edit.infoEntry_ = Now.infoEntry_; Edit.before_ = Now.infoBytes_; Edit.after_ = std::move(After);
        return Edit;
    }
    inline QString write(const BookEdit& Edit, BookChange* Change = nullptr)
    {
        BookWriter Writer(Edit); const auto Prepared = Writer.Prepare({}); if (!Prepared.HasValue()) return QString::fromStdString(Prepared.Failure().code_);
        auto Saved = Writer.Commit({}); if (!Saved.HasValue()) return QString::fromStdString(Saved.Failure().code_);
        if (!Saved.Value().cleanup_.empty()) return "cleanup " + QString::fromStdString(Saved.Value().cleanup_.front().code_);
        if (Change) *Change = std::move(Saved.Value());
        return {};
    }
    inline JobResult runJob(Result<PreparedJob> Job, const std::function<void(JobScheduler&, const std::string&)>& During = {})
    {
        if (!Job.HasValue()) { qWarning() << Job.Failure().code_.c_str(); return {}; }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Started = Scheduler.Submit(std::move(Job.Value().request_), std::move(Job.Value().task_));
        if (!Started.HasValue()) { qWarning() << Started.Failure().code_.c_str(); return {}; }
        if (During) During(Scheduler, Started.Value().id_);
        if (Started.Value().completion_.wait_for(std::chrono::seconds(60)) != std::future_status::ready) return {};
        return Started.Value().completion_.get();
    }
    inline QStringList leftovers(const QString& Folder)
    {
        auto Names = QDir(Folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        Names.removeIf([](const QString& Name) { return !Name.contains(".hc-") && !Name.endsWith(".tmp"); });
        return Names;
    }
}
