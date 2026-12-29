#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/books/core/library.hpp"
/// 공통 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QPainter>
#include <QPdfWriter>

namespace hc::books::sample
{
    struct Book
    {
        QString id_, title_;
        Kind kind_;
        QString author_, publisher_;
        QStringList genres_;
        int year_;
        QString extension_;
        int volumes_, done_;
        ReadState state_;
        int current_, page_, pages_, rating_, last_;
        QString color_, summary_;
    };
    inline QList<Book> Books()
    {
        return { { "moon",
                   "달빛 식당",
                   Kind::Comic,
                   "한서우",
                   "모퉁이북스",
                   { "판타지", "일상" },
                   2024,
                   "cbz",
                   12,
                   2,
                   ReadState::Reading,
                   3,
                   36,
                   186,
                   5,
                   20,
                   "#27345E",
                   "밤에만 문을 여는 작은 식당에 바다와 산에서 온 손님들이 찾아온다. 주인 고양이는 손님이 두고 간 "
                   "이야기로 다음 날의 수프를 끓인다." },
                 { "cat",
                   "퇴근길 고양이",
                   Kind::Webtoon,
                   "오은재",
                   "",
                   { "일상", "코미디" },
                   2025,
                   "cbz",
                   1,
                   0,
                   ReadState::Reading,
                   1,
                   23,
                   84,
                   4,
                   19,
                   "#4A3B6B",
                   "퇴근길마다 같은 골목에서 마주치는 얼룩 고양이와 붕어빵 가게 이야기. 전 84화." },
                 { "alley",
                   "골목 끝 책방",
                   Kind::Epub,
                   "이도윤",
                   "등불출판",
                   { "소설" },
                   2023,
                   "epub",
                   1,
                   0,
                   ReadState::Reading,
                   1,
                   24,
                   100,
                   5,
                   18,
                   "#24364A",
                   "늘 셔터가 내려져 있던 골목 끝 집에 불이 켜진다. 망가진 책을 고치는 할머니와 우연히 등 값을 치르게 "
                   "된 정우의 한 해." },
                 { "silver",
                   "은빛 공방",
                   Kind::Comic,
                   "정다온",
                   "모퉁이북스",
                   { "판타지" },
                   2022,
                   "cbz",
                   9,
                   8,
                   ReadState::Reading,
                   9,
                   0,
                   178,
                   4,
                   17,
                   "#6A5B8C",
                   "도시에 하나 남은 은세공 공방을 물려받은 소녀가 톱니와 주문을 함께 두드린다." },
                 { "net",
                   "처음 배우는 네트워크",
                   Kind::Pdf,
                   "박준오",
                   "새벽공학",
                   { "컴퓨터" },
                   2022,
                   "pdf",
                   1,
                   0,
                   ReadState::Reading,
                   1,
                   24,
                   312,
                   0,
                   16,
                   "#1F4FA3",
                   "주소와 이름, 연결과 전송을 그림으로 풀어 쓴 입문서." },
                 { "summer",
                   "여름의 지도",
                   Kind::Epub,
                   "김새봄",
                   "등불출판",
                   { "소설" },
                   2025,
                   "epub",
                   1,
                   0,
                   ReadState::Reading,
                   1,
                   61,
                   100,
                   4,
                   15,
                   "#C79A10",
                   "할아버지가 남긴 접힌 지도를 따라 네 친구가 여름을 건넌다." },
                 { "diver",
                   "별을 줍는 잠수부",
                   Kind::Comic,
                   "사라 윤",
                   "파랑상자",
                   { "SF", "모험" },
                   2026,
                   "cbz",
                   6,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   172,
                   0,
                   0,
                   "#123A5E",
                   "하늘의 별이 바다로 떨어진 뒤, 별을 건져 파는 잠수부들의 이야기." },
                 { "season",
                   "열두 번째 계절",
                   Kind::Epub,
                   "강로운",
                   "먼바다",
                   { "SF" },
                   2026,
                   "epub",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   100,
                   0,
                   0,
                   "#2B313B",
                   "계절이 열두 개로 갈라진 행성에서 마지막 계절을 기다리는 기록관." },
                 { "birds",
                   "우리 동네 새 도감",
                   Kind::Pdf,
                   "임하늘",
                   "",
                   { "자연" },
                   2026,
                   "pdf",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   148,
                   0,
                   0,
                   "#4C7A55",
                   "창밖에서 만날 수 있는 새 예순 가지를 사진과 울음소리 설명으로 담았다." },
                 { "rail",
                   "철도원 일지",
                   Kind::Comic,
                   "문경태",
                   "파랑상자",
                   { "역사", "드라마" },
                   2019,
                   "cbr",
                   4,
                   4,
                   ReadState::Done,
                   4,
                   204,
                   204,
                   5,
                   9,
                   "#7A5A34",
                   "산골 간이역을 지킨 세 세대 철도원의 일지를 그림으로 옮겼다." },
                 { "roof",
                   "옥상의 밤",
                   Kind::Comic,
                   "오은재",
                   "모퉁이북스",
                   { "스릴러" },
                   2021,
                   "cbz",
                   3,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   160,
                   0,
                   0,
                   "#A83226",
                   "정전된 도시, 옥상에 모인 이웃들 가운데 한 사람이 거짓말을 한다." },
                 { "inn",
                   "별난 여관",
                   Kind::Comic,
                   "남지호",
                   "",
                   { "코미디", "판타지" },
                   2020,
                   "cb7",
                   5,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   190,
                   0,
                   0,
                   "#24523F",
                   "요괴만 묵을 수 있는 여관에 사람 손님이 예약을 넣었다." },
                 { "fox",
                   "여우비 소동",
                   Kind::Webtoon,
                   "남지호",
                   "",
                   { "판타지", "코미디" },
                   2023,
                   "cbz",
                   1,
                   1,
                   ReadState::Done,
                   1,
                   52,
                   52,
                   4,
                   8,
                   "#B8455A",
                   "여우비가 내리는 날에만 열리는 우산 가게. 전 52화." },
                 { "wave",
                   "파도의 문법",
                   Kind::Epub,
                   "서해인",
                   "먼바다",
                   { "에세이" },
                   2024,
                   "epub",
                   1,
                   1,
                   ReadState::Done,
                   1,
                   100,
                   100,
                   5,
                   7,
                   "#1C5C73",
                   "섬에서 지낸 한 해를 물때에 맞추어 적은 산문." },
                 { "north",
                   "북쪽 정원",
                   Kind::Epub,
                   "유하린",
                   "등불출판",
                   { "소설" },
                   2022,
                   "epub",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   100,
                   0,
                   0,
                   "#5E8B69",
                   "눈 아래에서 자라는 꽃을 돌보는 정원사의 편지." },
                 { "algo",
                   "조용한 알고리즘",
                   Kind::Epub,
                   "최민겸",
                   "새벽공학",
                   { "과학" },
                   2025,
                   "epub",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   100,
                   0,
                   0,
                   "#3A424E",
                   "줄 서기와 길 찾기처럼 일상에 숨은 규칙을 읽는 과학 산문." },
                 { "type",
                   "타이포그래피 노트",
                   Kind::Pdf,
                   "조안나",
                   "",
                   { "디자인" },
                   2018,
                   "pdf",
                   1,
                   1,
                   ReadState::Done,
                   1,
                   96,
                   96,
                   4,
                   6,
                   "#C63A25",
                   "한글 활자를 다루며 적은 짧은 메모 모음." },
                 { "bread",
                   "집에서 굽는 빵",
                   Kind::Pdf,
                   "장미소",
                   "",
                   { "요리" },
                   2021,
                   "pdf",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   120,
                   0,
                   0,
                   "#A8662C",
                   "오븐 하나로 시작하는 빵 마흔 가지." },
                 { "camera",
                   "카메라 사용 설명서",
                   Kind::Pdf,
                   "",
                   "",
                   { "설명서" },
                   2020,
                   "pdf",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   212,
                   0,
                   0,
                   "#5F5E55",
                   "KM-200 한국어 설명서." },
                 { "scan",
                   "20261102_scan",
                   Kind::Comic,
                   "",
                   "",
                   {},
                   0,
                   "zip",
                   1,
                   0,
                   ReadState::Unread,
                   1,
                   0,
                   44,
                   0,
                   0,
                   "#8B8A7C",
                   "" } };
    }
    inline QImage Picture( const Book& B, int Page = 1 )
    {
        QImage Image( 180, B.kind_ == Kind::Webtoon ? 1080 : 270, QImage::Format_RGB32 );
        Image.fill( QColor( B.color_ ) );
        QPainter Painter( &Image );
        Painter.setPen( Qt::NoPen );
        Painter.setBrush( QColor( 255, 218, 133 ) );
        Painter.drawEllipse( 22 + Page % 42, 44, 88, 88 );
        Painter.setBrush( QColor( 255, 255, 255, 96 ) );
        Painter.drawPolygon( QPolygon{ { 0, 217 }, { 90, 112 }, { 180, 222 }, { 180, 250 }, { 0, 250 } } );
        return Image;
    }
    inline QByteArray Png( const Book& B, int Page = 1 )
    {
        QBuffer Data;
        Data.open( QIODevice::WriteOnly );
        Picture( B, Page ).save( &Data, "PNG" );
        return Data.data();
    }
    inline bool Write( const QString& Path, const QByteArray& Data )
    {
        QFile File( Path );
        return File.open( QIODevice::WriteOnly ) && File.write( Data ) == Data.size();
    }
    inline QByteArray Comic( const Book& B, int Number, int Pages = 3 )
    {
        document::epub::detail::StoredZipWriter Zip( {} );
        if( B.id_ != "scan" )
        {
            auto Xml =
                QString( "<ComicInfo><Series>%1</Series><Number>%2</Number><Writer>%3</Writer>"
                         "<Publisher>%4</Publisher><Year>%5</Year><Genre>%6</Genre><Summary>%7</Summary></ComicInfo>" )
                    .arg( B.title_.toHtmlEscaped(), QString::number( Number ), B.author_.toHtmlEscaped(),
                          B.publisher_.toHtmlEscaped(), QString::number( B.year_ ), B.genres_.join( ", " ),
                          B.summary_.toHtmlEscaped() );
            Zip.Add( "ComicInfo.xml", Xml.toUtf8() );
        }
        for( int I = 1; I <= Pages; ++I )
            Zip.Add( QString( "%1.png" ).arg( I, 3, 10, QChar( '0' ) ), Png( B, I ) );
        return Zip.Finish();
    }
    inline QByteArray Epub( const Book& B, QString Extra = {} )
    {
        document::epub::detail::StoredZipWriter Zip( {} );
        Zip.Add( "mimetype", "application/epub+zip" );
        Zip.Add(
            "META-INF/container.xml",
            R"(<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="OPS/book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)" );
        Zip.Add( "OPS/book.opf",
                 QString( R"(<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">urn:sample:%1</dc:identifier>
<dc:title>%2</dc:title><dc:creator>%3</dc:creator><dc:language>ko</dc:language>
<dc:date>%4</dc:date><dc:subject>%5</dc:subject><dc:publisher>%6</dc:publisher>
<dc:description>%7</dc:description><meta property="dcterms:modified">2026-01-01T00:00:00Z</meta>%8</metadata>
<manifest><item id="i" href="cover.png" media-type="image/png" properties="cover-image"/>
<item id="p" href="chapter.xhtml" media-type="application/xhtml+xml"/>
<item id="n" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/></manifest>
<spine><itemref idref="p"/></spine></package>)" )
                     .arg( B.id_, B.title_.toHtmlEscaped(), B.author_, QString::number( B.year_ ), B.genres_.value( 0 ),
                           B.publisher_, B.summary_.toHtmlEscaped(), Extra )
                     .toUtf8() );
        Zip.Add( "OPS/cover.png", Png( B ) );
        Zip.Add(
            "OPS/nav.xhtml",
            R"(<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><head><title>Contents</title></head><body><nav epub:type="toc"><ol><li><a href="chapter.xhtml">1</a></li></ol></nav></body></html>)" );
        Zip.Add(
            "OPS/chapter.xhtml",
            QString(
                R"(<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%1</title></head><body><p>%2</p></body></html>)" )
                .arg( B.title_, B.summary_.toHtmlEscaped() )
                .toUtf8() );
        return Zip.Finish();
    }
    inline bool Pdf( const QString& Path, const Book& B, int Pages = 1 )
    {
        QPdfWriter Pdf( Path );
        Pdf.setTitle( B.title_ );
        Pdf.setAuthor( B.author_ );
        QPainter P( &Pdf );
        if( !P.isActive() )
            return false;
        for( int I = 1; I <= Pages; ++I )
        {
            if( I > 1 && !Pdf.newPage() )
                return false;
            P.drawImage( QRect( 0, 0, Pdf.width(), Pdf.height() ), Picture( B, I ) );
        }
        return P.end();
    }
    inline Reading PositionFor( const Book& B, int Number )
    {
        Reading R;
        R.state_ = Number <= B.done_ ? ReadState::Done : Number == B.current_ ? B.state_ : ReadState::Unread;
        if( R.state_ != ReadState::Unread )
        {
            R.position_.pageCount_ = B.pages_;
            R.position_.page_ = R.state_ == ReadState::Done ? B.pages_ - 1 : qMax( 0, B.page_ - 1 );
            R.position_.progress_ = R.state_ == ReadState::Done ? 1. : double( B.page_ ) / B.pages_;
            R.lastReadMs_ =
                QDateTime::currentMSecsSinceEpoch() - ( 21 - B.last_ ) * 3600000LL - ( B.current_ - Number ) * 60000LL;
        }
        return R;
    }
    inline Listing SampleListing()
    {
        Listing L;
        for( const auto& B : Books() )
        {
            Work W;
            W.id_ = B.id_;
            W.metadata_ = {
                B.title_, B.volumes_ > 1 ? B.title_ : QString{}, {}, B.author_, B.publisher_, B.summary_, B.genres_,
                B.year_ };
            W.state_ = B.state_;
            W.rating_ = B.rating_;
            W.isNew_ = QStringList{ "diver", "season", "birds" }.contains( B.id_ );
            for( int N = 1; N <= B.volumes_; ++N )
            {
                if( B.id_ == "roof" && N == 2 )
                {
                    W.gaps_ << N;
                    continue;
                }
                Volume V;
                V.metadata_ = W.metadata_;
                V.kind_ = B.kind_;
                V.episodic_ = V.kind_ == Kind::Webtoon;
                V.id_ = V.coverKey_ = B.id_ + "-" + QString::number( N );
                V.folder_ = B.kind_ == Kind::Comic ? "D:/만화" : B.kind_ == Kind::Webtoon ? "//NAS/Comics" : "D:/책";
                V.metadata_.number_ = QString::number( N );
                V.path_ = V.folder_ + "/" + B.title_ + ( B.volumes_ > 1 ? " " + QString::number( N ) : QString{} ) +
                          "." + B.extension_;
                V.reading_ = PositionFor( B, N );
                V.availability_ = Availability::Ready;
                V.isNew_ = W.isNew_;
                V.hasMetadata_ = B.id_ != "scan";
                if( N == B.current_ )
                    W.currentVolumeId_ = V.id_;
                W.volumes_ << V;
                ++L.volumeCount_;
            }
            L.works_ << W;
            if( W.state_ == ReadState::Reading && L.continuing_.size() < 4 )
                L.continuing_ << W;
        }
        L.shelves_ = { { "bed", "자기 전에", false, {}, { "moon", "alley", "wave", "summer" } },
                       { "kid", "아이와 함께", false, {}, { "birds", "fox", "inn" } },
                       { "work", "일할 때 보는 책", false, {}, { "net", "type", "algo" } } };
        return L;
    }
    inline Folder WriteBooks( const QString& Directory, bool FullPages = true )
    {
        Folder Root{ Directory };
        Root.automatic_ = false;
        Root.kinds_ << Kind::Pdf;
        if( !QDir().mkpath( Directory ) )
            return {};
        for( const auto& B : Books() )
            for( int N = 1; N <= B.volumes_; ++N )
            {
                if( B.id_ == "roof" && N == 2 )
                    continue;
                const auto Path =
                    QDir( Directory )
                        .filePath( B.title_ + ( B.volumes_ > 1 ? " " + QString::number( N ) : QString{} ) + "." +
                                   B.extension_ );
                if( B.kind_ == Kind::Pdf )
                {
                    if( !Pdf( Path, B, FullPages ? B.pages_ : 1 ) )
                        return {};
                }
                else if( !Write( Path, B.kind_ == Kind::Epub ? Epub( B ) : Comic( B, N, FullPages ? B.pages_ : 3 ) ) )
                    return {};
            }
        return Root;
    }
    inline QList<Change> ReadingChanges( const Listing& L )
    {
        QList<Change> Out;
        for( const auto& B : Books() )
            for( const auto& W : L.works_ )
                if( W.metadata_.title_ == B.title_ )
                {
                    Out.append( Rate{ W.id_, B.rating_ } );
                    for( const auto& V : W.volumes_ )
                    {
                        auto R = PositionFor( B, qMax( 1, V.metadata_.number_.toInt() ) );
                        if( R.state_ != ReadState::Unread )
                            Out.append( SetReading{ V.id_, R } );
                    }
                }
        return Out;
    }
}
