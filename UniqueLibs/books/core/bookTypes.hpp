#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QList>
#include <QStringList>
#include <QtGlobal>

namespace hc::books
{
    enum class Kind { Comic, Webtoon, Epub, Pdf };
    enum class ReadState { Unread, Reading, Done };
    enum class Direction { Automatic, RightToLeft, LeftToRight };
    enum class Availability { Pending, Ready, Offline, Missing, Locked, Damaged, Busy };
    enum class View { Cover, Spine, List };
    enum class Layout { Both, ShelfWide, ReadWide };
    enum class Sort { Recent, Title, Author, Added, Rating };

    struct Folder
    {
        QString path_;
        QList<Kind> kinds_ = { Kind::Comic, Kind::Webtoon, Kind::Epub };
        QStringList exclusions_;
        bool recursive_ = true;
        bool automatic_ = true;
    };

    struct Settings
    {
        QList<Folder> folders_;
        View initialView_ = View::Cover;
        bool grouped_ = true;
        bool resume_ = true;
        int newDays_ = 14;
        Direction direction_ = Direction::Automatic;
        bool finishOnLastPage_ = true;
        bool askNext_ = true;
    };

    struct Paths
    {
        QString configDirectory_;
        QString coverDirectory_;
        bool useIndexer_ = true;
        bool privateReading_ = false;
    };

    struct Position
    {
        int page_ = -1;              // 내부 쪽은 0부터 센다. 전자책은 locator로 복원한다.
        int pageCount_ = 0;
        double relative_ = 0;        // 웹툰 그림 안의 위치다.
        double progress_ = -1;       // 책 전체에서 읽은 비율이다. 모르면 -1이다.
        QString pageId_, pageName_;
        int part_ = 0;
        QString locator_;
    };

    struct Reading
    {
        ReadState state_ = ReadState::Unread;
        Position position_;
        Direction direction_ = Direction::Automatic;
        qint64 lastReadMs_ = 0;
    };

    struct Metadata
    {
        QString title_, series_, number_, author_, publisher_, summary_;
        QStringList genres_;
        int year_ = 0;
        Direction direction_ = Direction::Automatic;
    };

    struct Volume
    {
        QString id_, path_, folder_, coverKey_, numberSource_, error_;
        Metadata metadata_;
        Kind kind_ = Kind::Comic;
        Availability availability_ = Availability::Pending;
        Reading reading_;
        qint64 bytes_ = 0;
        qint64 modifiedMs_ = 0;
        qint64 addedMs_ = 0;
        bool hasMetadata_ = false;
        int readablePages_ = 0;     // 손상 전에 확인한 처음부터의 연속 쪽 수다.
        bool isNew_ = false;
        bool episodic_ = false;     // 웹툰의 그림 한 장이 한 화인 경우다.
    };

    struct Work
    {
        QString id_, currentVolumeId_;
        Metadata metadata_;
        QList<Volume> volumes_;      // 빠진 권은 가짜 파일로 만들지 않는다.
        QList<int> gaps_;
        ReadState state_ = ReadState::Unread;
        int rating_ = 0;
        bool isNew_ = false;
    };

    struct Query
    {
        QString category_ = QStringLiteral( "all" );
        QString text_;
        QHash<QString, QStringList> filters_;
        Sort sort_ = Sort::Recent;
    };

    struct Shelf
    {
        QString id_, name_;
        bool smart_ = false;
        Query query_;
        QStringList workIds_;
    };

    struct Listing
    {
        quint64 revision_ = 0;
        Query query_;
        QList<Work> works_, continuing_;
        QList<Shelf> shelves_;
        QHash<QString, int> categories_;
        QHash<QString, QHash<QString, int>> facets_;
        int volumeCount_ = 0;
    };

    struct FolderSuggestion
    {
        Folder folder_;
        int comics_ = 0;
        int epubs_ = 0;
        int pdfs_ = 0;
        int subfolders_ = 0;
        qint64 bytes_ = 0;
    };

    struct ScanStatus
    {
        QString folder_, error_;
        QHash<Kind, int> counts_;
        int found_ = 0;
        int processed_ = 0;
        int works_ = 0;
        bool running_ = false;
        bool offline_ = false;
        bool indexed_ = false;
    };
}
