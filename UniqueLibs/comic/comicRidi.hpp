#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFound.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QUrl>

namespace hc::comic
{
    // What a page of ridibooks.com shows. The page is one the user opened; only the
    // data it carries for its own script is read, never cookies or the account.
    struct RidiPage
    {
        // Check: the site wants to know that a person is there. Adult: it asks for the age.
        enum class Kind { Other, Work, Search, Adult, Check };
        Kind kind_ = Kind::Other;
        // The address is a book, but the data belongs to the page before it: the site
        // changed the address without loading.
        bool stale_ = false;
        QString id_;
        // Work: the work, the volume of the page and the list of volumes. Search: the results.
        QList<FoundBook> books_;
    };
    bool IsRidi(const QUrl& Url);
    // The number in "/books/123"; empty for other pages.
    QString RidiBook(const QUrl& Url);
    QUrl RidiSearch(const QString& Query);
    // Values: "title", "next" (text of __NEXT_DATA__), "linked" (texts of ld+json), "check".
    RidiPage ParseRidi(const QUrl& Url, const QJsonObject& Values);
    // Read in the page, gives the values above.
    QString RidiReader();
}
