#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFields.hpp"
#include "comicName.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QList>
#include <QMap>
#include <QStringList>
#include <optional>

namespace hc::comic
{
    // One entry of a service: a volume, or a whole work.
    struct FoundBook
    {
        // Shown as the source of the values: "만화규장각", "YES24", "리디북스".
        QString service_;
        QString id_, series_, title_, publisher_, genre_, summary_, url_, cover_;
        QStringList writers_, pencillers_, translators_, tags_;
        // "2024-03-15"; a value of ComicInfo; two letters.
        QString date_, isbn_, age_, country_;
        std::optional<int> volume_, count_;
        bool chapters_ = false, complete_ = false, webtoon_ = false;
        // A set of several volumes has values for the work, but is no volume.
        bool set_ = false;
        double rating_ = 0;
    };
    struct FoundPeople { QStringList writers_, pencillers_, translators_; };
    // "홍길동 글/김그림 그림/이옮김 역", "가, 나, 다 그림". Names without a role get the one given.
    FoundPeople ParsePeople(const QString& Text, bool Penciller = false);
    // Marks of a shop ("[고화질]", "[세트]") are taken out, the number and "[연재]" are read.
    void SplitShopTitle(const QString& Title, FoundBook& Out);
    // "전체 이용가", "15세 이상": a value of AgeRating, or nothing.
    QString AgeRatingOf(const QString& Text, bool Adult = false);
    // "20210826", "2021-08-26", "2021년 8월 26일".
    QString DateOf(const QString& Text);
    // Without tags and entities, with the line breaks.
    QString PlainSummary(const QString& Html);
    // Words which sell the book instead of telling what it is about: "별점1000개이상".
    bool IsSalesTag(const QString& Tag);

    struct ServiceReply
    {
        QList<FoundBook> books_;
        int total_ = 0;
        // "comic-online-key", "comic-online-response"; empty when it was read.
        QString error_;
    };
    ServiceReply ParseKmas(const QByteArray& Bytes);
    ServiceReply ParseYes24(const QByteArray& Bytes);

    struct FoundValue { QString text_, label_; bool operator==(const FoundValue&) const = default; };
    // One series in one unit, with the values of every service which knows it.
    struct FoundWork
    {
        QString title_, publisher_, cover_, country_;
        QStringList authors_, services_;
        bool chapters_ = false, complete_ = false, webtoon_ = false;
        // The number the service tells; otherwise the highest volume which was found.
        std::optional<int> count_;
        int highest_ = 0;
        // For the whole work.
        QMap<Key, FoundValue> values_;
        // By number.
        QMap<int, QList<FoundBook>> volumes_;
        int score_ = 0;
        QString reason_;

        // Volume by volume, the first service which has the value wins.
        FoundValue ValueOf(int Volume, Key Id) const;
        // "한여울 · 예시출판 · 12권 완결"
        QString Detail(bool Publisher = true) const;
        QString Address(const std::optional<int>& Volume) const;
    };
    QList<FoundWork> GroupWorks(const QList<FoundBook>& Books);

    // What the files tell about the work.
    struct WantedWork
    {
        QString title_;
        QStringList authors_;
        QList<int> volumes_;
        std::optional<int> count_;
        bool chapters_ = false, complete_ = false;
        QString Query() const;
        // The same for all volumes of the series.
        QString Id() const;
    };
    WantedWork WantedOf(const QList<BookName>& Names);
    // "별빛 서점의 고양이 01–12권"
    QString FilesText(const WantedWork& Files, bool Padded = true);
    // 0 to 100, with the reason: "제목 · 작가 같음, 12권 중 5권".
    void Compare(FoundWork& Work, const WantedWork& Wanted);
    // The best ones first; what has little in common is left out.
    QList<FoundWork> RankWorks(QList<FoundWork> Works, const WantedWork& Wanted);
    // The first one is good enough to be taken without a question.
    bool IsCertain(const QList<FoundWork>& Works, int Certain);
    // How many are about as good as the first one, itself included.
    int AlikeCount(const QList<FoundWork>& Works);
}
