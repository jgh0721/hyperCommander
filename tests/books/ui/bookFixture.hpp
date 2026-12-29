#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/books/ui/bookPages.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>

namespace hc::books::ui
{

    inline Settings fixtureSettings()
    {
        Settings S;
        S.folders_ = { { "D:\\만화", { Kind::Comic, Kind::Webtoon } },
                       { "D:\\책", { Kind::Epub, Kind::Pdf } },
                       { "\\\\NAS\\Comics", { Kind::Comic, Kind::Webtoon } } };
        return S;
    }
    inline Listing fixture()
    {
        Listing L;
        auto add = [&]( QString Id, QString Title, QString Type, QString Author, QString Publisher, QStringList Genres, int Year,
                        QString Ext, int Count, int Read, int Now, int Page, int Pages, int Stars, QString Added, QString Last,
                        QString Path, qint64 Bytes, QString Summary, QString Source, bool New ) {
            Work W;
            W.id_ = Id;
            W.metadata_ = { Title, Count > 1 ? Title : QString(), {}, Author, Publisher, Summary, Genres, Year };
            W.rating_ = Stars;
            W.isNew_ = New;
            W.state_ = Read == Count ? ReadState::Done : Read || Page ? ReadState::Reading : ReadState::Unread;
            if ( Id == "roof" )
                W.gaps_ << 2;
            for ( int I = 1; I <= Count; ++I )
            {
                if ( W.gaps_.contains( I ) )
                    continue;
                Volume V;
                V.id_ = Id + ":" + QString::number( I );
                V.metadata_ = W.metadata_;
                if ( Count > 1 )
                    V.metadata_.number_ = QString::number( I );
                V.availability_ = Availability::Ready;
                V.isNew_ = New;
                V.path_ = Path + "\\" + Title +
                          ( Count > 1 ? "\\" + Title + QString( " %1" ).arg( I, 2, 10, QChar( '0' ) ) : QString() ) + "." + Ext;
                V.folder_ = Path;
                V.episodic_ = Type == "webtoon";
                V.kind_ = Type == "comic" ? Kind::Comic : Type == "epub" ? Kind::Epub : Type == "pdf" ? Kind::Pdf : Kind::Webtoon;
                V.hasMetadata_ = Source != "없음" && Source != "파일 이름";
                V.numberSource_ = Source;
                V.bytes_ = Bytes;
                auto Date = []( QString Text ) {
                    return QDateTime( QDate::fromString( "2026. " + Text, "yyyy. MM. dd." ), QTime( 12, 0 ) ).toMSecsSinceEpoch();
                };
                V.addedMs_ = Date( Added );
                V.reading_.state_ = I <= Read ? ReadState::Done : I == Now && Page ? ReadState::Reading : ReadState::Unread;
                auto& P = V.reading_.position_;
                P.pageCount_ = Pages;
                P.page_ = I <= Read ? Pages - 1 : I == Now ? Page - 1 : -1;
                P.progress_ = double( P.page_ + 1 ) / Pages;
                if ( I == Now )
                {
                    W.currentVolumeId_ = V.id_;
                    V.reading_.lastReadMs_ =
                        Last == "어제" ? QDateTime::currentDateTime().addDays( -1 ).toMSecsSinceEpoch() : Date( Last );
                }
                if ( Id == "moon" )
                    V.coverKey_ = "c-moon" + QString::number( I );
                else if ( I == ( Id == "silver" ? 9 : 1 ) )
                    V.coverKey_ = "c-" + Id;
                W.volumes_ << V;
            }
            auto State = W.state_ == ReadState::Done ? "done" : W.state_ == ReadState::Reading ? "reading" : "unread";
            L.categories_["all"]++;
            L.categories_[State]++;
            if ( New )
                L.categories_["new"]++;
            L.categories_["kind:" + Type]++;
            L.categories_["dir:" + Path]++;
            if ( !Author.isEmpty() )
                L.categories_["author:" + Author]++;
            if ( !Publisher.isEmpty() )
                L.categories_["pub:" + Publisher]++;
            for ( auto& G : Genres )
            {
                L.categories_["genre:" + G]++;
                L.facets_["genre"][G]++;
            }
            L.facets_["kind"][Type]++;
            L.facets_["state"][State]++;
            if ( !Author.isEmpty() )
                L.facets_["author"][Author]++;
            L.facets_["rate"][Stars > 3 ? "high" : Stars ? "low" : "none"]++;
            if ( Year )
                L.facets_["year"][Year >= 2024 ? "2024+" : Year >= 2020 ? "2020-2023" : "2019-"]++;
            if ( W.state_ == ReadState::Reading && Page && L.continuing_.size() < 4 )
                L.continuing_ << W;
            L.volumeCount_ += int( W.volumes_.size() );
            L.works_ << W;
        };
        add( "moon", "달빛 식당", "comic", "한서우", "모퉁이북스", { "판타지", "일상" }, 2024, "cbz", 12, 2, 3, 36, 186, 5, "12. 02.",
             "어제", "D:\\만화", 224395264,
             "밤에만 문을 여는 작은 식당에 바다와 산에서 온 손님들이 찾아온다. 주인 고양이는 손님이 두고 간 이야기로 다음 날의 "
             "수프를 끓인다.",
             "ComicInfo.xml", false );
        add( "cat", "퇴근길 고양이", "webtoon", "오은재", "", { "일상", "코미디" }, 2025, "cbz", 1, 0, 1, 23, 84, 4, "11. 20.",
             "어제", "\\\\NAS\\Comics", 1202590843, "퇴근길마다 같은 골목에서 마주치는 얼룩 고양이와 붕어빵 가게 이야기. 전 84화.",
             "파일 이름", false );
        add( "alley", "골목 끝 책방", "epub", "이도윤", "등불출판", { "소설" }, 2023, "epub", 1, 0, 1, 24, 100, 5, "11. 11.",
             "12. 27.", "D:\\책", 1929380,
             "늘 셔터가 내려져 있던 골목 끝 집에 불이 켜진다. 망가진 책을 고치는 할머니와 우연히 등 값을 치르게 된 정우의 한 해.",
             "OPF", false );
        add( "silver", "은빛 공방", "comic", "정다온", "모퉁이북스", { "판타지" }, 2022, "cbz", 9, 8, 9, 0, 178, 4, "10. 03.",
             "12. 24.", "D:\\만화", 207618048, "도시에 하나 남은 은세공 공방을 물려받은 소녀가 톱니와 주문을 함께 두드린다.",
             "ComicInfo.xml", false );
        add( "net", "처음 배우는 네트워크", "pdf", "박준오", "새벽공학", { "컴퓨터" }, 2022, "pdf", 1, 0, 1, 24, 312, 0, "10. 21.",
             "12. 22.", "D:\\책", 40475034, "주소와 이름, 연결과 전송을 그림으로 풀어 쓴 입문서.", "PDF 속성", false );
        add( "summer", "여름의 지도", "epub", "김새봄", "등불출판", { "소설" }, 2025, "epub", 1, 0, 1, 61, 100, 4, "09. 14.",
             "12. 19.", "D:\\책", 2422211, "할아버지가 남긴 접힌 지도를 따라 네 친구가 여름을 건넌다.", "OPF", false );
        add( "diver", "별을 줍는 잠수부", "comic", "사라 윤", "파랑상자", { "SF", "모험" }, 2026, "cbz", 6, 0, 1, 0, 172, 0,
             "12. 28.", "", "D:\\만화", 1299227607, "하늘의 별이 바다로 떨어진 뒤, 별을 건져 파는 잠수부들의 이야기.",
             "ComicInfo.xml", true );
        add( "season", "열두 번째 계절", "epub", "강로운", "먼바다", { "SF" }, 2026, "epub", 1, 0, 1, 0, 100, 0, "12. 27.", "",
             "D:\\책", 1174405, "계절이 열두 개로 갈라진 행성에서 마지막 계절을 기다리는 기록관.", "OPF", true );
        add( "birds", "우리 동네 새 도감", "pdf", "임하늘", "", { "자연" }, 2026, "pdf", 1, 0, 1, 0, 148, 0, "12. 26.", "", "D:\\책",
             96888422, "창밖에서 만날 수 있는 새 예순 가지를 사진과 울음소리 설명으로 담았다.", "PDF 속성", true );
        add( "rail", "철도원 일지", "comic", "문경태", "파랑상자", { "역사", "드라마" }, 2019, "cbr", 4, 4, 4, 204, 204, 5, "03. 08.",
             "11. 03.", "D:\\만화", 736100352, "산골 간이역을 지킨 세 세대 철도원의 일지를 그림으로 옮겼다.", "ComicInfo.xml",
             false );
        add( "roof", "옥상의 밤", "comic", "오은재", "모퉁이북스", { "스릴러" }, 2021, "cbz", 3, 0, 1, 0, 160, 0, "08. 30.", "",
             "\\\\NAS\\Comics", 511705088, "정전된 도시, 옥상에 모인 이웃들 가운데 한 사람이 거짓말을 한다.", "ComicInfo.xml",
             false );
        add( "inn", "별난 여관", "comic", "남지호", "", { "코미디", "판타지" }, 2020, "cb7", 5, 0, 1, 0, 190, 0, "07. 02.", "",
             "\\\\NAS\\Comics", 955252736, "요괴만 묵을 수 있는 여관에 사람 손님이 예약을 넣었다.", "파일 이름", false );
        add( "fox", "여우비 소동", "webtoon", "남지호", "", { "판타지", "코미디" }, 2023, "cbz", 1, 1, 1, 52, 52, 4, "05. 17.",
             "10. 12.", "\\\\NAS\\Comics", 671088640, "여우비가 내리는 날에만 열리는 우산 가게. 전 52화.", "파일 이름", false );
        add( "wave", "파도의 문법", "epub", "서해인", "먼바다", { "에세이" }, 2024, "epub", 1, 1, 1, 100, 100, 5, "04. 22.",
             "09. 30.", "D:\\책", 964690, "섬에서 지낸 한 해를 물때에 맞추어 적은 산문.", "OPF", false );
        add( "north", "북쪽 정원", "epub", "유하린", "등불출판", { "소설" }, 2022, "epub", 1, 0, 1, 0, 100, 0, "06. 11.", "",
             "D:\\책", 1436549, "눈 아래에서 자라는 꽃을 돌보는 정원사의 편지.", "OPF", false );
        add( "algo", "조용한 알고리즘", "epub", "최민겸", "새벽공학", { "과학" }, 2025, "epub", 1, 0, 1, 0, 100, 0, "09. 01.", "",
             "D:\\책", 6375342, "줄 서기와 길 찾기처럼 일상에 숨은 규칙을 읽는 과학 산문.", "OPF", false );
        add( "type", "타이포그래피 노트", "pdf", "조안나", "", { "디자인" }, 2018, "pdf", 1, 1, 1, 96, 96, 4, "02. 19.", "08. 14.",
             "D:\\책", 25270682, "한글 활자를 다루며 적은 짧은 메모 모음.", "PDF 속성", false );
        add( "bread", "집에서 굽는 빵", "pdf", "장미소", "", { "요리" }, 2021, "pdf", 1, 0, 1, 0, 120, 0, "01. 25.", "", "D:\\책",
             57671680, "오븐 하나로 시작하는 빵 마흔 가지.", "PDF 속성", false );
        add( "camera", "카메라 사용 설명서", "pdf", "", "", { "설명서" }, 2020, "pdf", 1, 0, 1, 0, 212, 0, "01. 09.", "", "D:\\책",
             13316915, "KM-200 한국어 설명서.", "PDF 속성", false );
        add( "scan", "20261102_scan", "comic", "", "", {}, 0, "zip", 1, 0, 1, 0, 44, 0, "11. 02.", "", "D:\\만화", 64277709, "",
             "없음", false );
        std::stable_sort( L.works_.begin(), L.works_.end(), []( auto& A, auto& B ) {
            auto Order = []( auto& W ) { return W.state_ == ReadState::Reading ? 0 : W.state_ == ReadState::Done ? 1 : 2; };
            return Order( A ) < Order( B );
        } );
        L.shelves_ = { { "bed", "자기 전에", false, {}, { "moon", "alley", "wave", "summer" } },
                       { "kid", "아이와 함께", false, {}, { "birds", "fox", "inn" } },
                       { "work", "일할 때 보는 책", false, {}, { "net", "type", "algo" } },
                       { "sf", "안 읽은 SF", true, Query{ "all", {}, { { "state", { "unread" } }, { "genre", { "SF" } } } }, {} } };
        for ( auto& S : L.shelves_ )
            L.categories_[( S.smart_ ? "smart:" : "shelf:" ) + S.id_] = S.smart_ ? 2 : int( S.workIds_.size() );
        return L;
    }
    inline Work findWork( const Listing& L, const QString& Id )
    {
        for ( auto& W : L.works_ )
            if ( W.id_ == Id )
                return W;
        return {};
    }
    inline void applyFixture( Query Q, Listing& L )
    {
        L.query_ = Q;
        L.volumeCount_ = 0;
        L.works_.removeIf( [&]( const Work& W ) {
            if ( Q.category_ == "unread" && W.state_ != ReadState::Unread )
                return true;
            if ( Q.filters_.contains( "genre" ) && !W.metadata_.genres_.contains( "SF" ) )
                return true;
            if ( Q.filters_.contains( "state" ) && W.state_ != ReadState::Unread )
                return true;
            L.volumeCount_ += int( W.volumes_.size() );
            return false;
        } );
        if ( Q.filters_.contains( "genre" ) )
        {
            L.facets_["genre"].clear();
            for ( auto& W : fixture().works_ )
                if ( W.state_ == ReadState::Unread )
                    for ( auto& G : W.metadata_.genres_ )
                        L.facets_["genre"][G]++;
        }
    }
    inline void supplyImages( BookPage* Page )
    {
        QObject::connect( Page, &BookPage::coverRequested, Page, [Page]( Cover Request ) {
            auto Root = qEnvironmentVariable( "HC_BOOK_UI_IMAGES" );
            QImage I;
            if ( !Root.isEmpty() )
                I.load( QDir( Root ).filePath( Request.key_ + ".png" ) );
            if ( I.isNull() )
            {
                I = QImage( Request.pixels_, QImage::Format_RGB32 );
                I.fill( QColor::fromHsv( int( qHash( Request.key_ ) % 360 ), 120, 155 ) );
            }
            Page->SetCover( Request.key_, I );
        } );
    }
}
