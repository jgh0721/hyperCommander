#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicStore.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImage>

namespace hc::comic
{
    // A page is not read when it is larger than this.
    inline constexpr qint64 MaxPageBytes = 128ll << 20;
    // Fits into Bound; a smaller picture keeps its size.
    storage::Result<QImage> ReadPage(const QString& Path, const QString& Entry, QSize Bound, storage::OperationContext Context = {},
        std::shared_ptr<plugins::IArchiveBackend> Backend = {});
    QImage DecodePage(const QByteArray& Bytes, QSize Bound);
    // From the header of the picture; invalid when the format is not known.
    QSize PageSizeOf(const QByteArray& Bytes);
    // Webtoon pictures are long strips. Judged by a few pages; the first one is often a banner.
    bool LooksLikeStrip(const QList<QSize>& Sizes);
    // The size of every picture, in the order of Images; invalid where the format is not known.
    // Done gets the count of the pictures which are read.
    storage::Result<QList<QSize>> ReadPageSizes(const Book& Source, storage::OperationContext Context = {}, std::shared_ptr<plugins::IArchiveBackend> Backend = {},
        const std::function<void(qsizetype Done)>& Done = {});
    // The first page is the cover, the names tell some of the others. Sizes come with FillPageSizes.
    QList<Page> BuildPages(const QList<BookImage>& Images);
    // For pages without a size. A wide picture between tall ones is a double page.
    // First: the place of the first picture in Pages, one after a new cover.
    void FillPageSizes(QList<Page>& Pages, const QList<BookImage>& Images, const QList<QSize>& Sizes, int First = 0);
    // The work of BookEdit::fillPages_. A picture which cannot be read leaves its size out.
    storage::Result<storage::Unit> FillPages(BookEdit& Edit, storage::OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend = {});
    storage::Result<bool> IsStrip(const Book& Source, storage::OperationContext Context = {}, std::shared_ptr<plugins::IArchiveBackend> Backend = {});
}
