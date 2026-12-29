#include "stdafx.h"
#include "store.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
#include <cmath>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QRegularExpression>

namespace hc::books::detail
{
    namespace
    {
        void Exists( Db& D, const QString& Id )
        {
            Require( One( D, "SELECT 1 FROM volumes WHERE id=?", { Id } ).isValid(), "volume-not-found" );
        }
        QString WorkFor( Db& D, const Volume& V, const QString& GroupKey, const QString& Old )
        {
            auto WorkId = One( D, "SELECT id FROM works WHERE groupKey=?", { GroupKey } ).toString();
            const auto& M = V.metadata_;
            const auto Time = Now();
            // 마지막 한 권까지 같은 작품이면 경로·표기 교정 뒤에도 책장과 별점은 그 자리에 남긴다.
            if( WorkId.isEmpty() && !Old.isEmpty() &&
                !One( D, "SELECT 1 FROM volumes WHERE workId=? AND id<>? LIMIT 1", { Old, V.id_ } ).isValid() )
            {
                Run( D, "UPDATE works SET groupKey=?,updatedMs=? WHERE id=?", { GroupKey, Time, Old } );
                WorkId = Old;
            }
            if( WorkId.isEmpty() )
            {
                WorkId = Id();
                Run( D,
                     "INSERT INTO works(id,groupKey,rating,updatedMs) VALUES(?,?,coalesce((SELECT rating FROM works "
                     "WHERE id=?),0),?)",
                     { WorkId, GroupKey, Old, Time } );
            }
            if( !Old.isEmpty() && WorkId != Old )
            {
                Run( D, "INSERT OR IGNORE INTO shelf_items SELECT shelfId,?,ordinal FROM shelf_items WHERE workId=?",
                     { WorkId, Old } );
                Run( D, "UPDATE works SET rating=(SELECT rating FROM works WHERE id=?) WHERE id=? AND rating=0",
                     { Old, WorkId } );
            }
            Run( D, "UPDATE works SET title=?,author=?,publisher=?,year=?,summary=?,updatedMs=? WHERE id=?",
                 { M.series_.isEmpty() ? M.title_ : M.series_, M.author_, M.publisher_, M.year_, M.summary_, Time,
                   WorkId } );
            return WorkId;
        }
        void Refresh( Db& D, const QSet<QString>& Changed )
        {
            Rows Read( D, "SELECT v.metadataJson,o.patchJson FROM volumes v LEFT JOIN overrides o ON v.id=o.volumeId "
                          "WHERE workId=?" );
            Rows Clear( D, "DELETE FROM genres WHERE workId=?" ), Add( D, "INSERT OR IGNORE INTO genres VALUES(?,?)" );
            for( const auto& Id : Changed )
            {
                if( Id.isEmpty() )
                    continue;
                Clear.Bind( { Id } );
                Clear.Next();
                Read.Bind( { Id } );
                while( Read.Next() )
                {
                    auto Metadata = Decode( Object( Read.Text( 0 ) ), Object( Read.Text( 1 ) ) );
                    for( const auto& Genre : Metadata.genres_ )
                    {
                        Add.Bind( { Id, Genre } );
                        Add.Next();
                    }
                }
            }
        }
        void Edit( Db& D, const QString& Id, const QJsonObject& Fields, const QString& Fixed, QSet<QString>& Changed )
        {
            Rows R(
                D,
                "SELECT v.path,v.kind,v.metadataJson,v.workId,o.patchJson,o.seriesKey,v.numberSource FROM volumes v "
                "LEFT JOIN overrides o ON o.volumeId=v.id WHERE v.id=?",
                { Id } );
            Require( R.Next(), "volume-not-found" );
            Volume V;
            V.id_ = Id;
            V.path_ = R.Text( 0 );
            V.kind_ = Kind( R.Int( 1 ) );
            const auto Original = Object( R.Text( 2 ) );
            auto Patch = Object( R.Text( 4 ) );
            for( auto I = Fields.begin(); I != Fields.end(); ++I )
            {
                if( Original.value( I.key() ) != I.value() || !Fixed.isEmpty() )
                    Patch.insert( I.key(), I.value() );
                else
                    Patch.remove( I.key() );
            }
            V.metadata_ = Decode( Original, Patch );
            const auto Series = Fixed.isNull() ? R.Text( 5 ) : Fixed;
            const auto Work = WorkFor( D, V, Series.isEmpty() ? Group( V ) : Series, R.Text( 3 ) );
            Changed << Work << R.Text( 3 );
            Run( D,
                 "INSERT INTO overrides(volumeId,patchJson,seriesKey,updatedMs) VALUES(?,?,?,?) ON CONFLICT(volumeId) "
                 "DO UPDATE SET patchJson=excluded.patchJson,seriesKey=excluded.seriesKey,updatedMs=excluded.updatedMs",
                 { Id, Json( Patch ), Series, Now() } );
            Run( D, "UPDATE volumes SET workId=?,number=?,numberSource=?,updatedMs=? WHERE id=?",
                 { Work, V.metadata_.number_,
                   Patch.contains( "number" ) ? QString( "직접 입력" ) : Original["numberSource"].toString(), Now(),
                   Id } );
        }
        void UpdateItems( Db& D, const ShelfItems& Items, Stop Token )
        {
            const auto Smart = One( D, "SELECT smart FROM shelves WHERE id=?", { Items.shelfId_ } );
            Require( Smart.isValid(), "shelf-not-found" );
            Require( !Smart.toBool(), "shelf-smart" );
            // 트랜잭션 안에서 현재 순서의 끝만 확인한다. 다른 창이 넣은 작품은 그대로 둔다.
            Rows Work( D, "SELECT 1 FROM works WHERE id=?" );
            auto Validate = [&]( const QString& Id ) {
                Check( Token );
                Work.Bind( { Id } );
                Require( Work.Next(), "work-not-found" );
            };
            Rows Remove( D, "DELETE FROM shelf_items WHERE shelfId=? AND workId=?" );
            for( const auto& Id : Items.remove_ )
            {
                Validate( Id );
                Remove.Bind( { Items.shelfId_, Id } );
                Remove.Next();
            }
            auto Last =
                One( D, "SELECT coalesce(max(ordinal),-1) FROM shelf_items WHERE shelfId=?", { Items.shelfId_ } )
                    .toLongLong();
            Rows Add( D, "INSERT INTO shelf_items(shelfId,workId,ordinal) VALUES(?,?,?) ON CONFLICT(shelfId,workId) DO "
                         "NOTHING" );
            for( const auto& Id : Items.add_ )
            {
                Validate( Id );
                Add.Bind( { Items.shelfId_, Id, ++Last } );
                Add.Next();
            }
            Run( D, "UPDATE shelves SET updatedMs=? WHERE id=?", { Now(), Items.shelfId_ } );
        }
        void PutShelf( Db& D, const Shelf& S )
        {
            Require( !S.name_.trimmed().isEmpty(), "shelf-name" );
            const auto ShelfId = S.id_.isEmpty() ? Id() : S.id_;
            if( !S.id_.isEmpty() )
                Require( One( D, "SELECT 1 FROM shelves WHERE id=?", { ShelfId } ).isValid(), "shelf-not-found" );
            Run( D,
                 "INSERT INTO shelves VALUES(?,?,?,?,(SELECT coalesce(max(ordinal),0)+1 FROM shelves),?) "
                 "ON CONFLICT(id) DO UPDATE SET "
                 "name=excluded.name,smart=excluded.smart,queryJson=excluded.queryJson,updatedMs=excluded.updatedMs",
                 { ShelfId, S.name_, int( S.smart_ ), S.smart_ ? QVariant( Json( Encode( S.query_ ) ) ) : QVariant{},
                   Now() } );
            Run( D, "DELETE FROM shelf_items WHERE shelfId=?", { ShelfId } );
            if( !S.smart_ )
            {
                int Index = 0;
                for( const auto& Work : S.workIds_ )
                    Run( D, "INSERT OR IGNORE INTO shelf_items VALUES(?,?,?)", { ShelfId, Work, Index++ } );
            }
        }
    }
    void SaveReading( Db& D, const SetReading& Value, qint64 Updated, bool Restore )
    {
        Exists( D, Value.volumeId_ );
        const auto& R = Value.reading_;
        auto& P = R.position_;
        Require( P.page_ >= -1 && P.pageCount_ >= 0 && ( !P.pageCount_ || P.page_ < P.pageCount_ ) && P.part_ >= 0 &&
                     ( P.progress_ == -1 || ( P.progress_ >= 0 && P.progress_ <= 1 ) ) && P.relative_ >= 0 &&
                     P.relative_ <= 1 && R.lastReadMs_ >= 0 && unsigned( R.state_ ) <= 2 &&
                     unsigned( R.direction_ ) <= 2,
                 "reading-range" );
        Run( D, R"sql(INSERT INTO reading VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)
 ON CONFLICT(volumeId) DO UPDATE SET opened=max(reading.opened,excluded.opened),state=excluded.state,page=excluded.page,pageCount=excluded.pageCount,
 pageId=excluded.pageId,pageName=excluded.pageName,part=excluded.part,relative=excluded.relative,locator=excluded.locator,
 progress=excluded.progress,direction=excluded.direction,lastReadMs=excluded.lastReadMs,updatedMs=excluded.updatedMs
 WHERE ? OR (reading.updatedMs<=excluded.updatedMs AND (reading.lastReadMs<=excluded.lastReadMs OR excluded.state=0)))sql",
             { Value.volumeId_, int( R.state_ ), P.page_, P.pageCount_, P.pageId_, P.pageName_, P.part_, P.relative_,
               P.locator_, P.progress_, int( R.direction_ ), R.lastReadMs_, Updated,
               int( R.state_ != ReadState::Unread || R.lastReadMs_ > 0 ), int( Restore ) } );
    }
    void Apply( Db& D, const Change& Value, Stop Token )
    {
        QSet<QString> Changed;
        if( auto R = std::get_if<SetReading>( &Value ) )
            SaveReading( D, *R, Now() );
        else if( auto Rating = std::get_if<Rate>( &Value ) )
        {
            Require( Rating->rating_ >= 0 && Rating->rating_ <= 5, "rating-range" );
            Require( One( D, "UPDATE works SET rating=?,updatedMs=? WHERE id=? RETURNING id",
                          { Rating->rating_, Now(), Rating->workId_ } )
                         .isValid(),
                     "work-not-found" );
        }
        else if( auto Metadata = std::get_if<EditMetadata>( &Value ) )
            Edit( D, Metadata->volumeId_, Encode( Metadata->metadata_ ), {}, Changed );
        else if( auto Cover = std::get_if<SetCover>( &Value ) )
        {
            Exists( D, Cover->volumeId_ );
            Require( Cover->imagePath_.isEmpty() ||
                         ( QDir::isAbsolutePath( Cover->imagePath_ ) && !Cover->imagePath_.contains( QChar::Null ) ),
                     "cover-path" );
            Run( D,
                 "INSERT INTO overrides(volumeId,coverSource,updatedMs,coverTrusted) VALUES(?,?,?,1) ON "
                 "CONFLICT(volumeId) "
                 "DO UPDATE SET coverSource=excluded.coverSource,updatedMs=excluded.updatedMs,coverTrusted=1",
                 { Cover->volumeId_, Cover->imagePath_, Now() } );
            Run( D, "UPDATE volumes SET coverKey=?,updatedMs=? WHERE id=?", { Id(), Now(), Cover->volumeId_ } );
        }
        else if( auto Fix = std::get_if<FixSeries>( &Value ) )
        {
            Require( !Fix->numbersByVolume_.isEmpty(), "series-empty" );
            auto GroupKey = Fix->series_.trimmed().isEmpty() ? QString( "" ) : "manual:" + Id();
            // 작품 전체의 제목이나 번호만 바꾸는 경우 기존 선택과 책장 연결을 보존한다.
            if( !GroupKey.isEmpty() )
            {
                const auto First = Fix->numbersByVolume_.constBegin().key();
                const auto Old = One( D, "SELECT workId FROM volumes WHERE id=?", { First } ).toString();
                Rows Members( D, "SELECT id FROM volumes WHERE workId=?", { Old } );
                bool All = !Old.isEmpty();
                int Count = 0;
                while( Members.Next() )
                {
                    ++Count;
                    All &= Fix->numbersByVolume_.contains( Members.Text( 0 ) );
                }
                if( All && Count == Fix->numbersByVolume_.size() )
                    Run( D, "UPDATE works SET groupKey=?,updatedMs=? WHERE id=?", { GroupKey, Now(), Old } );
            }
            for( auto I = Fix->numbersByVolume_.begin(); I != Fix->numbersByVolume_.end(); ++I )
            {
                Check( Token );
                Edit( D, I.key(), { { "series", Fix->series_.trimmed() }, { "number", I.value() } }, GroupKey,
                      Changed );
            }
        }
        else if( auto Item = std::get_if<Shelf>( &Value ) )
            PutShelf( D, *Item );
        else if( auto Items = std::get_if<ShelfItems>( &Value ) )
            UpdateItems( D, *Items, Token );
        else if( auto Remove = std::get_if<RemoveShelf>( &Value ) )
            Require( One( D, "DELETE FROM shelves WHERE id=? RETURNING id", { Remove->shelfId_ } ).isValid(),
                     "shelf-not-found" );
        else if( auto Hide = std::get_if<HideVolumes>( &Value ) )
            for( const auto& Id : Hide->volumeIds_ )
            {
                Check( Token );
                Exists( D, Id );
                Run( D, "UPDATE volumes SET hidden=?,updatedMs=? WHERE id=?", { int( Hide->hidden_ ), Now(), Id } );
            }
        else
            throw QString( "unsupported-change" );
        Refresh( D, Changed );
    }

    namespace
    {
        bool SameBook( const Metadata& Before, const Metadata& After )
        {
            auto Clean = []( const QString& Text ) {
                return Text.normalized( QString::NormalizationForm_KC ).simplified().toCaseFolded();
            };
            if( !Before.series_.isEmpty() || !After.series_.isEmpty() )
            {
                if( Clean( Before.series_ ) != Clean( After.series_ ) )
                    return false;
                if( Clean( Before.number_ ) == Clean( After.number_ ) )
                    return true;
                bool A = false, B = false;
                auto L = Before.number_.toDouble( &A ), R = After.number_.toDouble( &B );
                return A && B && L == R;
            }
            return !Before.title_.isEmpty() && Clean( Before.title_ ) == Clean( After.title_ );
        }
        void RemapPage( Db& D, const Entry& E, int OldCount )
        {
            auto Count = E.volume_.reading_.position_.pageCount_;
            if( Count <= 0 )
                return;
            Rows Read( D, "SELECT page,pageCount,pageName,state FROM reading WHERE volumeId=?", { E.volume_.id_ } );
            if( !Read.Next() )
                return;
            auto Page = Read.Int( 0 );
            if( Count >= qMax( OldCount, Read.Int( 1 ) ) && Page < Count )
                return;
            auto Name = Read.Text( 2 );
            if( !Name.isEmpty() && E.pages_.count( Name ) == 1 )
                Page = int( E.pages_.indexOf( Name ) );
            else
                Page = qBound( -1, Page, Count - 1 );
            const double Progress = Read.Int( 3 ) == int( ReadState::Done ) ? 1.
                                    : Page < 0                              ? -1.
                                                                            : double( Page + 1 ) / Count;
            Run( D,
                 "UPDATE reading SET page=?,pageCount=?,pageName=?,pageId='',progress=?,updatedMs=? WHERE volumeId=?",
                 { Page, Count, E.pages_.value( Page ), Progress, Now(), E.volume_.id_ } );
        }
    }
    void Merge( Db& D, ScanResult& Batch, Stop Token, bool Explicit )
    {
        const auto Folder = Key( Batch.status_.folder_ );
        const auto RunId = Id();
        const auto Time = Now();
        if( Batch.status_.offline_ )
        {
            Run( D, "UPDATE volumes SET availability=?,error=? WHERE folderKey=? AND availability NOT IN (?,?)",
                 { int( Availability::Offline ), Batch.status_.error_, Folder, int( Availability::Missing ),
                   int( Availability::Offline ) } );
            Run( D, "INSERT INTO scans VALUES(?,?,NULL,?) ON CONFLICT(folderKey) DO UPDATE SET error=excluded.error",
                 { Folder, RunId, Batch.status_.error_ } );
            return;
        }
        QHash<QString, int> Incoming;
        for( const auto& E : std::as_const( Batch.entries_ ) )
        {
            ++Incoming[E.fileKey_];
            ++Incoming[E.fingerprint_];
        }
        QSet<QString> Changed;
        Rows Existing( D,
                       "SELECT id,fileKey,fingerprint,workId,metadataJson,availability FROM volumes WHERE pathKey=?" );
        for( auto& E : Batch.entries_ )
        {
            Check( Token );
            auto& V = E.volume_;
            auto Path = Key( V.path_ );
            Existing.Bind( { Path } );
            auto Current = Existing.Next() ? Existing.Text( 0 ) : QString{};
            bool ReSaved = false;
            if( Explicit )
            {
                Require( Current.isEmpty() || Current == V.id_, "relocate-conflict" );
                Require( One( D, "SELECT path FROM volumes WHERE id=?", { V.id_ } ).toString() == E.oldPath_,
                         "relocate-stale" );
            }
            else if( !Current.isEmpty() )
            {
                const auto Original = Object( Existing.Text( 4 ) );
                ReSaved = !E.deferred_ && Existing.Int( 5 ) != int( Availability::Pending ) &&
                          SameBook( Decode( Original ), V.metadata_ );
                if( E.deferred_ || Existing.Int( 5 ) == int( Availability::Pending ) ||
                    ( !E.fileKey_.isEmpty() && E.fileKey_ == Existing.Text( 1 ) ) ||
                    ( !E.fingerprint_.isEmpty() && E.fingerprint_ == Existing.Text( 2 ) ) ||
                    ( E.fileKey_.isEmpty() && E.fingerprint_.isEmpty() ) || Current == Batch.editedVolumeId_ ||
                    ReSaved )
                {
                    V.id_ = Current;
                    RemapPage( D, E, Original["pages"].toInt() );
                }
                else
                {
                    // 경로를 재사용한 새 파일에 이전 독서 기록이 붙지 않게 한다.
                    Run( D, "UPDATE volumes SET pathKey=NULL,availability=?,error='replaced',updatedMs=? WHERE id=?",
                         { int( Availability::Missing ), Time, Current } );
                }
            }
            if( V.id_.isEmpty() )
            {
                for( const auto& Match : { E.fileKey_, E.fingerprint_ } )
                {
                    if( Match.isEmpty() || Incoming.value( Match ) != 1 )
                        continue;
                    Rows Other( D,
                                Match == E.fileKey_ ? "SELECT id,pathKey FROM volumes WHERE fileKey=? LIMIT 2"
                                                    : "SELECT id,pathKey FROM volumes WHERE fingerprint=? LIMIT 2",
                                { Match } );
                    if( !Other.Next() )
                        continue;
                    const auto Id = Other.Text( 0 ), OldPath = Other.Text( 1 );
                    if( !Other.Next() && Batch.absent_.contains( OldPath ) )
                    {
                        V.id_ = Id;
                        break;
                    }
                }
            }
            auto Metadata = Encode( V.metadata_ );
            if( V.episodic_ )
                Metadata.insert( "episodic", true );
            Metadata.insert( "hasMetadata", V.hasMetadata_ );
            Metadata.insert( "readable", V.readablePages_ );
            Metadata.insert( "pages", V.reading_.position_.pageCount_ );
            Metadata.insert( "numberSource", V.numberSource_ );
            QString Old, Fixed, Selected;
            if( !V.id_.isEmpty() )
            {
                Rows R( D,
                        "SELECT workId,patchJson,seriesKey,coverSource FROM volumes LEFT JOIN overrides ON volumeId=id "
                        "WHERE id=?",
                        { V.id_ } );
                Require( R.Next(), "volume-not-found" );
                Old = R.Text( 0 );
                auto Patch = Object( R.Text( 1 ) );
                V.metadata_ = Decode( Metadata, Patch );
                if( Patch.contains( "number" ) )
                    V.numberSource_ = "직접 입력";
                Fixed = R.Text( 2 );
                Selected = R.Text( 3 );
                if( V.availability_ == Availability::Busy )
                {
                    Run( D, "UPDATE volumes SET availability=?,error=?,seenRun=? WHERE id=?",
                         { int( V.availability_ ), V.error_, RunId, V.id_ } );
                    continue;
                }
                // 파일명만 달라진 이동과 같은 권의 재저장은 작품 ID와 기존 묶음을 보존한다.
                if( ( Current != V.id_ || ReSaved ) && Fixed.isEmpty() )
                    Fixed = One( D, "SELECT groupKey FROM works WHERE id=?", { Old } ).toString();
            }
            else
                V.id_ = Id();
            const auto Work = WorkFor( D, V, Fixed.isEmpty() ? Group( V ) : Fixed, Old );
            Changed << Work << Old;
            const auto CoverKey = Hash( ( V.id_ + E.stamp_ + E.fingerprint_ + Selected ).toUtf8() );
            Run(
                D,
                R"sql(INSERT INTO volumes(id,workId,path,pathKey,folderKey,fileKey,fingerprint,kind,number,numberSource,
 bytes,modifiedMs,addedMs,seenRun,availability,error,metadataJson,coverKey,stamp,updatedMs,verified)
 VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,1)
 ON CONFLICT(id) DO UPDATE SET workId=excluded.workId,path=excluded.path,pathKey=excluded.pathKey,folderKey=excluded.folderKey,
 fileKey=excluded.fileKey,fingerprint=excluded.fingerprint,kind=excluded.kind,number=excluded.number,numberSource=excluded.numberSource,
 bytes=excluded.bytes,modifiedMs=excluded.modifiedMs,seenRun=excluded.seenRun,availability=excluded.availability,error=excluded.error,
 metadataJson=excluded.metadataJson,coverKey=excluded.coverKey,stamp=excluded.stamp,updatedMs=excluded.updatedMs,verified=1)sql",
                { V.id_,
                  Work,
                  V.path_,
                  Path,
                  Key( V.folder_ ),
                  E.fileKey_,
                  E.fingerprint_,
                  int( V.kind_ ),
                  V.metadata_.number_,
                  V.numberSource_,
                  V.bytes_,
                  V.modifiedMs_,
                  Time,
                  RunId,
                  int( V.availability_ ),
                  V.error_,
                  Json( Metadata ),
                  CoverKey,
                  E.stamp_,
                  Time } );
        }
        Refresh( D, Changed );
        if( !Explicit && !Batch.status_.running_ )
        {
            // 시작할 때 있던 권만 검사한다. 그 사이 다른 작업에서 옮겼거나 추가한 권은 건드리지 않는다.
            Rows Mark( D, "UPDATE volumes SET availability=?,error='comic-book-not-found',updatedMs=? "
                          "WHERE folderKey=? AND pathKey=? AND id=? AND availability<>?" );
            for( auto It = Batch.missing_.cbegin(); It != Batch.missing_.cend(); ++It )
            {
                Check( Token );
                Mark.Bind( { int( Availability::Missing ), Time, Folder, It.key(), It.value(),
                             int( Availability::Missing ) } );
                Mark.Next();
            }
            Run( D, "INSERT OR REPLACE INTO scans VALUES(?,?,?,NULL)", { Folder, RunId, Time } );
            Batch.status_.works_ = One( D,
                                        "SELECT count(DISTINCT workId) FROM volumes WHERE folderKey=? AND hidden=0 "
                                        "AND pathKey IS NOT NULL AND availability<>?",
                                        { Folder, int( Availability::Missing ) } )
                                       .toInt();
        }
    }
}
