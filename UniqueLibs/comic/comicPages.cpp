#include "stdafx.h"
#include "comicPages.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QRegularExpression>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicPages, "hc.comic.pages")

namespace hc::comic
{
    using namespace storage;

    QImage DecodePage(const QByteArray& Bytes, QSize Bound)
    {
        QBuffer Source; Source.setData(Bytes); Source.open(QIODevice::ReadOnly);
        QImageReader Reader(&Source); Reader.setDecideFormatFromContent(true); Reader.setAutoTransform(true);
        if (const auto Size = Reader.size(); Size.isValid() && Bound.isValid() && (Size.width() > Bound.width() || Size.height() > Bound.height()))
            // Decoding at the final size keeps the memory of a large page small.
            Reader.setScaledSize(Size.scaled(Bound, Qt::KeepAspectRatio).expandedTo({1, 1}));
        auto Image = Reader.read();
        if (!Image.isNull() && Bound.isValid() && (Image.width() > Bound.width() || Image.height() > Bound.height()))
            Image = Image.scaled(Bound, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return Image;
    }
    QSize PageSizeOf(const QByteArray& Bytes)
    {
        QBuffer Source; Source.setData(Bytes); Source.open(QIODevice::ReadOnly);
        QImageReader Reader(&Source); Reader.setDecideFormatFromContent(true);
        auto Size = Reader.size();
        if (Size.isValid() && Reader.transformation() & QImageIOHandler::TransformationRotate90) Size.transpose();
        return Size;
    }
    bool LooksLikeStrip(const QList<QSize>& Sizes)
    {
        int Known = 0, Long = 0;
        for (const auto& Size : Sizes) if (Size.width() > 0 && Size.height() > 0) { ++Known; Long += Size.height() >= Size.width() * 19 / 10; }
        return Known && Long * 2 > Known;
    }
    Result<QImage> ReadPage(const QString& Path, const QString& Entry, QSize Bound, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        auto Bytes = ReadBookEntry(Path, Entry, MaxPageBytes, std::move(Context), std::move(Backend));
        if (!Bytes.HasValue()) return Bytes.Failure();
        auto Image = DecodePage(Bytes.Value(), Bound);
        if (Image.isNull()) return Error{ErrorCategory::Unsupported, "comic-page-format", {"comic"}};
        return Image;
    }
    Result<QList<QSize>> ReadPageSizes(const Book& Source, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend, const std::function<void(qsizetype)>& Done)
    {
        QList<QSize> Out(Source.images_.size());
        if (Source.kind_ == BookKind::Folder)
        {
            const QDir Folder(Source.path_);
            for (qsizetype At = 0; At < Out.size(); ++At)
            {
                if (const auto Stop = Context.Check({"comic"})) return *Stop;
                QImageReader Reader(Folder.filePath(Source.images_[At].name_)); Reader.setDecideFormatFromContent(true);
                Out[At] = Reader.size();
                if (Out[At].isValid() && Reader.transformation() & QImageIOHandler::TransformationRotate90) Out[At].transpose();
                if (Done) Done(At + 1);
            }
            return Out;
        }
        QStringList Names; for (const auto& Image : Source.images_) Names << Image.name_;
        // The header is in the first part of nearly every picture; the rest is only read past.
        QByteArray Head; bool Known = false; qsizetype Count = 0;
        const auto Read = StreamBookEntries(Source.path_, Names, [&](qsizetype At, QByteArrayView Bytes, bool End) {
            if (!Known) {
                const bool First = Head.isEmpty();
                if (Head.size() + Bytes.size() <= MaxPageBytes) Head.append(Bytes);
                if (First || End) { Out[At] = PageSizeOf(Head); Known = Out[At].isValid(); }
            }
            if (End) { Head = {}; Known = false; if (Done) Done(++Count); } else if (Known) Head = {};
        }, std::move(Context), std::move(Backend));
        if (!Read.HasValue()) return Read.Failure();
        return Out;
    }
    QList<Page> BuildPages(const QList<BookImage>& Images)
    {
        static const QRegularExpression Back(QStringLiteral("(?:^|[^a-z])back(?:[ _-]?cover)?(?:[^a-z]|$)|뒤표지|뒷표지"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression Inner(QStringLiteral("(?:^|[^a-z])inner(?:[ _-]?cover)?(?:[^a-z]|$)|속표지"), QRegularExpression::CaseInsensitiveOption);
        QList<Page> Out; Out.reserve(Images.size());
        for (qsizetype At = 0; At < Images.size(); ++At)
        {
            Page Value; Value.image_ = int(At); Value.imageSize_ = Images[At].size_;
            const auto Stem = Images[At].name_.section('/', -1).section('.', 0, -2);
            if (!At) Value.type_ = "FrontCover"; else if (Back.match(Stem).hasMatch()) Value.type_ = "BackCover"; else if (Inner.match(Stem).hasMatch()) Value.type_ = "InnerCover";
            Out << std::move(Value);
        }
        return Out;
    }
    void FillPageSizes(QList<Page>& Pages, const QList<BookImage>& Images, const QList<QSize>& Sizes, int First)
    {
        int Known = 0, Tall = 0;
        for (const auto& Size : Sizes) if (Size.width() > 0 && Size.height() > 0) { ++Known; Tall += Size.height() > Size.width(); }
        for (auto& Value : Pages)
        {
            const int At = Value.image_ - First;
            if (At < 0 || At >= Images.size()) continue;
            if (Value.imageSize_ <= 0) Value.imageSize_ = Images[At].size_;
            if (Value.width_ > 0 || At >= Sizes.size() || Sizes[At].width() <= 0 || Sizes[At].height() <= 0) continue;
            Value.width_ = Sizes[At].width(); Value.height_ = Sizes[At].height();
            if (Tall * 2 > Known && Value.width_ > Value.height_) Value.doublePage_ = true;
        }
    }
    Result<Unit> FillPages(BookEdit& Edit, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        if (!Edit.fillPages_ || !Edit.after_) return Unit{};
        Edit.fillPages_ = false;
        const auto Source = ReadBook(Edit.path_, Context, Backend); if (!Source.HasValue()) return Source.Failure();
        const auto Sizes = ReadPageSizes(Source.Value(), Context, Backend);
        if (!Sizes.HasValue())
        {
            if (Sizes.Failure().category_ == ErrorCategory::Cancelled) return Sizes.Failure();
            qCInfo(lcComicPages) << "page sizes" << Sizes.Failure().code_.c_str(); return Unit{};
        }
        auto Info = ComicInfo::Parse(*Edit.after_); if (!Info) return Unit{};
        auto Pages = Info->Pages(); FillPageSizes(Pages, Source.Value().images_, Sizes.Value(), Edit.cover_ ? 1 : 0);
        Info->SetPages(Pages); Edit.after_ = Info->ToXml();
        return Unit{};
    }
    Result<bool> IsStrip(const Book& Source, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        const auto Count = Source.images_.size();
        if (Count < 2) return false;
        if (!Backend && Source.kind_ != BookKind::Folder) Backend = MakeBookBackend();
        QList<QSize> Sizes;
        QSet<qsizetype> Seen;
        for (const auto At : {qsizetype(1), Count / 2, Count - 1})
        {
            if (Seen.contains(At)) continue;
            Seen.insert(At);
            auto Bytes = ReadBookEntry(Source.path_, Source.images_[At].name_, MaxPageBytes, Context, Backend);
            if (!Bytes.HasValue()) return Bytes.Failure();
            Sizes << PageSizeOf(Bytes.Value());
        }
        return LooksLikeStrip(Sizes);
    }
}
