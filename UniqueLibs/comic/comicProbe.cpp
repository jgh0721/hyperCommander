#include "stdafx.h"
#include "comicProbe.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicName.hpp"
#include "comicPages.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicProbe, "hc.comic.probe")

namespace hc::comic
{
    using namespace storage;

    bool IsComicName(const QString& Name)
    {
        const auto Suffix = Name.section('.', -1).toLower();
        return Name.contains('.') && (Suffix == "cbz" || Suffix == "cb7" || Suffix == "cbr");
    }
    bool HoldsPages(const Book& Source)
    {
        const auto Pages = Source.images_.size();
        return Pages >= 3 && Source.others_ * 4 <= Pages;
    }
    bool EachFile(const QString& Folder, const std::function<bool(const QString&)>& Take)
    {
        QStringList Below;
        for (QDirIterator At(Folder, QDir::AllEntries | QDir::NoDotAndDotDot); At.hasNext();) {
            const auto Info = At.nextFileInfo();
            if (!Info.isDir()) { if (!Take(Info.filePath())) return false; }
            else if (!Info.isSymLink() && !Info.isJunction()) Below << Info.filePath();
        }
        return std::ranges::all_of(Below, [&](const QString& Path) { return EachFile(Path, Take); });
    }
    static void CountBooks(const QString& Folder, Probed& Out, OperationContext& Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        // A menu waits for this: a second for the names, another one for a look inside.
        QElapsedTimer Clock; Clock.start(); QStringList Books;
        const bool All = EachFile(Folder, [&](const QString& Path) { if (Clock.elapsed() > 1000 || Context.Check({"comic"})) return false; if (IsComicName(Path)) Books << Path; return true; });
        Out.books_ = int(Books.size()); if (!Out.books_) return;
        if (!All || Books.size() > 40) { Out.infos_ = -1; return; }
        if (!Backend) Backend = MakeBookBackend();
        for (const auto& Path : std::as_const(Books)) {
            if (Clock.elapsed() > 2000 || Context.Check({"comic"})) { Out.infos_ = -1; return; }
            if (const auto Read = ReadBook(Path, Context, Backend); Read.HasValue()) Out.infos_ += Read.Value().HasInfo() || !Read.Value().sidecar_.isEmpty();
        }
    }
    static Probed probePages(const QString& Path, OperationContext& Context, std::shared_ptr<plugins::IArchiveBackend>& Backend)
    {
        Probed Out;
        if (QFileInfo(Path).isDir()) {
            // Most folders hold no pages. Do not list a huge one for a menu.
            int Seen = 0;
            for (QDirIterator At(Path, QDir::Files | QDir::Hidden); At.hasNext(); At.next()) if (++Seen > 5000 || Context.Check({"comic"})) return Out;
            if (Seen < 3) return Out;
        }
        if (!Backend) Backend = MakeBookBackend();
        const auto Read = ReadBook(Path, Context, Backend);
        if (!Read.HasValue()) { Out.failed_ = true; return Out; }
        const auto& Source = Read.Value();
        Out.info_ = Source.HasInfo() || !Source.sidecar_.isEmpty(); Out.writable_ = Source.Writable();
        if (!Out.info_ && !IsComicName(Path) && !HoldsPages(Source)) return Out;
        Out.pages_ = int(Source.images_.size());
        Out.strip_ = NameOfBook(Path, Source.kind_ == BookKind::Folder).webtoon_;
        // Pages of a solid archive are far apart; a menu does not wait for them.
        if (!Out.strip_ && (Source.kind_ == BookKind::Zip || Source.kind_ == BookKind::Folder))
            if (const auto Strip = IsStrip(Source, Context, Backend); Strip.HasValue()) Out.strip_ = Strip.Value();
        return Out;
    }

    Probed ProbeBook(const QString& Path, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        auto Out = probePages(Path, Context, Backend);
        if (!Out.pages_ && !Out.info_ && QFileInfo(Path).isDir()) CountBooks(Path, Out, Context, Backend);
        return Out;
    }

    void ComicProbe::Start(QList<std::pair<int, QString>> Items)
    {
        if (Items.isEmpty()) return;
        // Outlives the menus. Two readers at a time keep a disk with moving parts quiet.
        static auto* Pool = [] { auto* New = new QThreadPool(qApp); New->setMaxThreadCount(2); New->setObjectName("hc.comic.probe"); return New; }();
        QtConcurrent::run(Pool, [Items = std::move(Items), Token = stop_.get_token(), Owner = QPointer<ComicProbe>(this)] {
            OperationContext Context; Context.stopToken_ = Token;
            const auto Backend = MakeBookBackend();
            for (const auto& [Index, Path] : Items) {
                if (Token.stop_requested()) return;
                const auto Value = ProbeBook(Path, Context, Backend);
                if (Token.stop_requested()) return;
                QMetaObject::invokeMethod(qApp, [Owner, Index, Value] { if (Owner && Owner->report_) Owner->report_(Index, Value); }, Qt::QueuedConnection);
            }
        }).then([] {});
    }
}
