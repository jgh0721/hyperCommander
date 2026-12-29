#include "stdafx.h"
#include "store.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
#include <algorithm>
#include <cmath>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCollator>
#include <QLocale>

namespace hc::books::detail
{
    QJsonObject Encode( const Metadata& M )
    {
        return { { "title", M.title_ },
                 { "series", M.series_ },
                 { "number", M.number_ },
                 { "author", M.author_ },
                 { "publisher", M.publisher_ },
                 { "summary", M.summary_ },
                 { "genres", QJsonArray::fromStringList( M.genres_ ) },
                 { "year", M.year_ },
                 { "direction", int( M.direction_ ) } };
    }
    Metadata Decode( QJsonObject M, const QJsonObject& Patch )
    {
        for( auto I = Patch.begin(); I != Patch.end(); ++I )
            M.insert( I.key(), I.value() );
        Metadata Out{ M["title"].toString(),  M["series"].toString(),    M["number"].toString(),
                      M["author"].toString(), M["publisher"].toString(), M["summary"].toString() };
        for( const auto& G : M["genres"].toArray() )
            if( !G.toString().isEmpty() )
                Out.genres_ << G.toString();
        Out.genres_.removeDuplicates();
        Out.year_ = M["year"].toInt();
        Out.direction_ = Direction( M["direction"].toInt() );
        return Out;
    }
    QJsonObject Encode( const Query& Q )
    {
        QJsonObject Filters;
        for( auto I = Q.filters_.begin(); I != Q.filters_.end(); ++I )
            Filters[I.key()] = QJsonArray::fromStringList( I.value() );
        return { { "category", Q.category_ }, { "text", Q.text_ }, { "filters", Filters }, { "sort", int( Q.sort_ ) } };
    }
    Query DecodeQuery( const QJsonObject& O )
    {
        Query Q;
        Q.category_ = O["category"].toString( "all" );
        Q.text_ = O["text"].toString();
        Q.sort_ = Sort( O["sort"].toInt() );
        const auto Filters = O["filters"].toObject();
        for( auto I = Filters.begin(); I != Filters.end(); ++I )
            for( const auto& Item : I.value().toArray() )
                Q.filters_[I.key()] << Item.toString();
        return Q;
    }
    namespace
    {
        double Number( const Volume& V )
        {
            bool Ok = false;
            const auto N = V.metadata_.number_.toDouble( &Ok );
            return Ok && std::isfinite( N ) && N >= 0 ? N : std::numeric_limits<double>::infinity();
        }
        void Complete( Work& W )
        {
            auto& Volumes = W.volumes_;
            std::sort( Volumes.begin(), Volumes.end(), []( const Volume& L, const Volume& R ) {
                if( Number( L ) != Number( R ) )
                    return Number( L ) < Number( R );
                if( !std::isfinite( Number( L ) ) && L.metadata_.number_ != R.metadata_.number_ )
                    return L.metadata_.number_ < R.metadata_.number_;
                if( L.path_ != R.path_ )
                    return L.path_ < R.path_;
                return L.id_ < R.id_;
            } );
            W.metadata_ = Volumes.front().metadata_;
            if( !W.metadata_.series_.isEmpty() )
                W.metadata_.title_ = W.metadata_.series_;
            int Last = 0, Open = -1, Done = -1, Count = 0;
            for( int I = 0; I < Volumes.size(); ++I )
            {
                const auto& V = Volumes.at( I );
                double N = Number( V );
                if( N > 0 && N <= 1000000 && std::floor( N ) == N )
                {
                    if( Last && N - Last <= 1000 )
                        for( int G = Last + 1; G < N && W.gaps_.size() < 1000; ++G )
                            W.gaps_ << G;
                    Last = int( N );
                }
                if( V.reading_.state_ == ReadState::Done )
                {
                    ++Count;
                    if( Done < 0 || V.reading_.lastReadMs_ >= Volumes.at( Done ).reading_.lastReadMs_ )
                        Done = I;
                }
                if( V.reading_.state_ == ReadState::Reading &&
                    ( Open < 0 || V.reading_.lastReadMs_ > Volumes.at( Open ).reading_.lastReadMs_ ) )
                    Open = I;
                W.isNew_ |= V.isNew_;
                if( W.metadata_.author_.isEmpty() )
                    W.metadata_.author_ = V.metadata_.author_;
                if( W.metadata_.publisher_.isEmpty() )
                    W.metadata_.publisher_ = V.metadata_.publisher_;
                if( !W.metadata_.year_ )
                    W.metadata_.year_ = V.metadata_.year_;
                if( W.metadata_.summary_.isEmpty() )
                    W.metadata_.summary_ = V.metadata_.summary_;
                for( const auto& G : V.metadata_.genres_ )
                    if( !W.metadata_.genres_.contains( G ) )
                        W.metadata_.genres_ << G;
            }
            W.state_ = Count == Volumes.size()  ? ReadState::Done
                       : ( Open >= 0 || Count ) ? ReadState::Reading
                                                : ReadState::Unread;
            if( Open < 0 && W.state_ == ReadState::Reading )
                for( int I = 1; I <= Volumes.size(); ++I )
                {
                    int At = ( Done + I ) % Volumes.size();
                    if( Volumes.at( At ).reading_.state_ != ReadState::Done )
                    {
                        Open = At;
                        break;
                    }
                }
            W.currentVolumeId_ = Volumes.at( qMax( 0, Open ) ).id_;
        }
        struct Row
        {
            const Work* work_;
            qint64 recent_ = 0, added_ = 0;
            QStringList categories_;
            QHash<QString, QStringList> values_;
            bool Matches( const Query& Q, QHash<QString, QHash<QString, int>>* Facets = nullptr ) const
            {
                if( !categories_.contains( Q.category_ ) && !Q.category_.isEmpty() )
                    return false;
                const auto& M = work_->metadata_;
                if( !Q.text_.isEmpty() && !M.title_.contains( Q.text_, Qt::CaseInsensitive ) &&
                    !M.author_.contains( Q.text_, Qt::CaseInsensitive ) &&
                    !M.publisher_.contains( Q.text_, Qt::CaseInsensitive ) )
                    return false;
                QString Miss;
                for( auto F = Q.filters_.begin(); F != Q.filters_.end(); ++F )
                {
                    if( F.value().isEmpty() )
                        continue;
                    bool Match = false;
                    for( const auto& V : values_.value( F.key() ) )
                        if( F.value().contains( V ) )
                        {
                            Match = true;
                            break;
                        }
                    if( !Match )
                    {
                        if( !Facets || !Miss.isEmpty() )
                            return false;
                        Miss = F.key();
                    }
                }
                if( Facets )
                    for( auto F = values_.begin(); F != values_.end(); ++F )
                        if( Miss.isEmpty() || Miss == F.key() )
                            for( const auto& V : F.value() )
                                ++( *Facets )[F.key()][V];
                return Miss.isEmpty();
            }
        };
    }
    void Catalog::Load( Db& D, const Settings& Scope, bool Private, Stop Token )
    {
        Transaction Read( D, false );
        revision_ = One( D, "SELECT revision FROM library" ).toULongLong();
        const auto Time = Now();
        expires_ = std::numeric_limits<qint64>::max();
        QHash<QString, Folder> Roots;
        for( const auto& F : Scope.folders_ )
            Roots.insert( Key( F.path_ ), F );
        QHash<QString, int> ByWork;
        Rows R( D, R"sql(SELECT v.id,v.path,v.folderKey,v.kind,v.availability,v.error,v.bytes,v.modifiedMs,v.addedMs,
 v.numberSource,v.coverKey,v.metadataJson,o.patchJson,v.workId,w.rating,
 r.state,r.page,r.pageCount,r.pageId,r.pageName,r.part,r.relative,r.locator,r.progress,r.direction,r.lastReadMs,r.opened
 FROM volumes v JOIN works w ON w.id=v.workId LEFT JOIN overrides o ON o.volumeId=v.id
 LEFT JOIN reading r ON r.volumeId=v.id WHERE v.hidden=0 AND v.pathKey IS NOT NULL)sql" );
        while( R.Next() )
        {
            Check( Token );
            auto Root = Roots.constFind( R.Text( 2 ) );
            if( Root == Roots.end() || !Root->kinds_.contains( Kind( R.Int( 3 ) ) ) ||
                !Permitted( *Root, R.Text( 1 ) ) )
                continue;
            Volume V;
            V.id_ = R.Text( 0 );
            V.path_ = R.Text( 1 );
            V.folder_ = Root->path_;
            V.kind_ = Kind( R.Int( 3 ) );
            V.availability_ = Availability( R.Int( 4 ) );
            V.error_ = R.Text( 5 );
            V.bytes_ = R.Long( 6 );
            V.modifiedMs_ = R.Long( 7 );
            V.addedMs_ = R.Long( 8 );
            V.numberSource_ = R.Text( 9 );
            V.coverKey_ = R.Text( 10 );
            const auto Raw = Object( R.Text( 11 ) );
            const auto Patch = Object( R.Text( 12 ) );
            V.metadata_ = Decode( Raw, Patch );
            V.episodic_ = V.kind_ == Kind::Webtoon && Raw["episodic"].toBool();
            V.hasMetadata_ = Raw["hasMetadata"].toBool() || !Patch.isEmpty();
            V.readablePages_ = Raw["readable"].toInt();
            auto& ReadStateValue = V.reading_;
            if( !Private && R[15].isValid() )
            {
                ReadStateValue.state_ = ReadState( R.Int( 15 ) );
                ReadStateValue.position_ = { R.Int( 16 ),  R.Int( 17 ),  R[21].toDouble(), R[23].toDouble(),
                                             R.Text( 18 ), R.Text( 19 ), R.Int( 20 ),      R.Text( 22 ) };
                ReadStateValue.direction_ = Direction( R.Int( 24 ) );
                ReadStateValue.lastReadMs_ = R.Long( 25 );
            }
            if( !ReadStateValue.position_.pageCount_ || V.availability_ == Availability::Damaged )
                ReadStateValue.position_.pageCount_ = Raw["pages"].toInt( ReadStateValue.position_.pageCount_ );
            const auto Expiry = V.addedMs_ + qBound( 0, Scope.newDays_, 36500 ) * 86400000LL;
            V.isNew_ = !R.Int( 26 ) && Expiry > Time;
            if( V.isNew_ )
                expires_ = qMin( expires_, Expiry );
            const auto WorkId = R.Text( 13 );
            if( !ByWork.contains( WorkId ) )
            {
                ByWork.insert( WorkId, int( works_.size() ) );
                Work W;
                W.id_ = WorkId;
                W.rating_ = R.Int( 14 );
                works_.append( W );
            }
            const int At = ByWork.value( WorkId );
            ids_.insert( V.id_, At );
            paths_.insert( Key( V.path_ ), At );
            works_[At].volumes_.append( std::move( V ) );
        }
        for( auto& W : works_ )
            Complete( W );
        Rows S( D, "SELECT id,name,smart,queryJson FROM shelves ORDER BY ordinal,id" );
        while( S.Next() )
        {
            Shelf Item{ S.Text( 0 ), S.Text( 1 ), bool( S.Int( 2 ) ), DecodeQuery( Object( S.Text( 3 ) ) ) };
            Rows Links( D, "SELECT workId FROM shelf_items WHERE shelfId=? ORDER BY ordinal", { Item.id_ } );
            while( Links.Next() )
                Item.workIds_ << Links.Text( 0 );
            shelves_ << Item;
        }
        Read.Commit( Token );
    }
    Work Catalog::Find( const FindVolume& Find ) const
    {
        auto At = Find.volumeId_.isEmpty() ? paths_.value( Key( Find.path_ ), -1 ) : ids_.value( Find.volumeId_, -1 );
        Require( At >= 0, "volume-not-found" );
        return works_.at( At );
    }
    Listing Catalog::List( const Query& Q, Stop Token ) const
    {
        Listing L;
        L.query_ = Q;
        L.revision_ = revision_;
        L.shelves_ = shelves_;
        QHash<QString, QStringList> Manual;
        for( const auto& S : shelves_ )
            if( !S.smart_ )
                for( const auto& W : S.workIds_ )
                    Manual[W] << "shelf:" + S.id_;
        QList<Row> Rows, Continuing;
        static const QStringList Kinds = { "comic", "webtoon", "epub", "pdf" },
                                 States = { "unread", "reading", "done" };
        for( const auto& W : works_ )
        {
            Check( Token );
            Row R{ &W };
            const auto& M = W.metadata_;
            const auto State = States.value( int( W.state_ ) );
            R.categories_ = { "all", State };
            R.categories_ += Manual.value( W.id_ );
            if( W.isNew_ )
                R.categories_ << "new";
            R.values_["state"] = { State };
            R.values_["rate"] = { W.rating_ >= 4 ? "high" : W.rating_ ? "low" : "none" };
            if( M.year_ > 0 )
                R.values_["year"] = { M.year_ >= 2024 ? "2024+" : M.year_ >= 2020 ? "2020-2023" : "2019-" };
            R.values_["genre"] = M.genres_;
            for( const auto& G : M.genres_ )
                R.categories_ << "genre:" + G;
            if( !M.author_.isEmpty() )
            {
                R.values_["author"] = { M.author_ };
                R.categories_ << "author:" + M.author_;
            }
            if( !M.publisher_.isEmpty() )
                R.categories_ << "pub:" + M.publisher_;
            for( const auto& V : W.volumes_ )
            {
                const auto K = Kinds.value( int( V.kind_ ) );
                if( !R.values_["kind"].contains( K ) )
                {
                    R.values_["kind"] << K;
                    R.categories_ << "kind:" + K;
                }
                const auto FolderKey = "dir:" + V.folder_;
                if( !R.categories_.contains( FolderKey ) )
                    R.categories_ << FolderKey;
                R.recent_ = qMax( R.recent_, V.reading_.lastReadMs_ );
                R.added_ = qMax( R.added_, V.addedMs_ );
            }
            for( const auto& S : shelves_ )
                if( S.smart_ && R.Matches( S.query_ ) )
                    R.categories_ << "smart:" + S.id_;
            for( const auto& C : R.categories_ )
                ++L.categories_[C];
            if( W.state_ == ReadState::Reading )
                Continuing << R;
            if( R.Matches( Q, &L.facets_ ) )
            {
                L.volumeCount_ += int( W.volumes_.size() );
                Rows << std::move( R );
            }
        }
        QCollator Korean{ QLocale( QLocale::Korean ) };
        Korean.setNumericMode( true );
        auto Less = [&]( const Row& A, const Row& B, Sort By ) {
            auto& Lhs = *A.work_;
            auto& Rhs = *B.work_;
            if( By == Sort::Recent && A.recent_ != B.recent_ )
                return A.recent_ > B.recent_;
            if( By == Sort::Added && A.added_ != B.added_ )
                return A.added_ > B.added_;
            if( By == Sort::Rating && Lhs.rating_ != Rhs.rating_ )
                return Lhs.rating_ > Rhs.rating_;
            if( By == Sort::Author )
                if( int C = Korean.compare( Lhs.metadata_.author_, Rhs.metadata_.author_ ) )
                    return C < 0;
            if( int C = Korean.compare( Lhs.metadata_.title_, Rhs.metadata_.title_ ) )
                return C < 0;
            return Lhs.id_ < Rhs.id_;
        };
        std::sort( Rows.begin(), Rows.end(), [&]( const Row& A, const Row& B ) { return Less( A, B, Q.sort_ ); } );
        for( const auto& R : std::as_const( Rows ) )
            L.works_ << *R.work_;
        const int Count = qMin( 4, int( Continuing.size() ) );
        std::partial_sort( Continuing.begin(), Continuing.begin() + Count, Continuing.end(),
                           [&]( const Row& A, const Row& B ) { return Less( A, B, Sort::Recent ); } );
        for( int I = 0; I < Count; ++I )
            L.continuing_ << *Continuing.at( I ).work_;
        return L;
    }
}
