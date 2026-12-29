#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "media.hpp"
#include "UniqueLibs/comic/comicPages.hpp"
/// 공통 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"
#include "commonLibs/document/imageVolume.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>

namespace hc::books::detail
{
    inline QList<qsizetype> SamplePages( qsizetype Count )
    {
        QList<qsizetype> Result{ 0 };
        if( Count > 1 )
            for( auto At : { qsizetype( 1 ), Count / 2, Count - 1 } )
                if( At != Result.last() )
                    Result << At;
        return Result;
    }

    struct ZipSample
    {
        comic::Book book_;
        QList<QSize> sizes_;
    };

    // 네트워크에서만 쓴다. 파일 끝의 지문 표본 안에 중앙 디렉터리가 전부 있고,
    // 페이지 이름과 배치가 단순한 ZIP만 처리한다. 다른 형식과 오류는 기존 판독기에 맡긴다.
    class NetworkZip
    {
        struct Member
        {
            QByteArray central_;
            qint64 begin_, end_;
        };
        QHash<QString, Member> members_;
        QStringList images_;
        QString info_;

        static quint16 word( const char* P ) { return qFromLittleEndian<quint16>( P ); }
        static quint32 number( const char* P ) { return qFromLittleEndian<quint32>( P ); }

        bool directory( const QByteArray& Tail, qint64 Size )
        {
            if( Tail.size() < 22 )
                return false;
            const auto End = Tail.constData() + Tail.size() - 22;
            const auto Count = word( End + 10 );
            const auto Length = number( End + 12 );
            const qint64 Central = number( End + 16 );
            if( number( End ) != 0x06054b50 || word( End + 20 ) || number( End + 4 ) || !Count ||
                Count != word( End + 8 ) || Length > Tail.size() - 22 || Central + Length != Size - 22 )
                return false;
            auto At = End - Length;
            QString Previous;
            document::PageOrder Order;
            for( int I = 0; I < Count; ++I )
            {
                if( End - At < 46 || number( At ) != 0x02014b50 )
                    return false;
                const auto Flags = word( At + 8 ), Method = word( At + 10 ), N = word( At + 28 );
                const int Record = 46 + N + word( At + 30 ) + word( At + 32 );
                const qint64 Offset = number( At + 42 );
                const auto Mode = ( number( At + 38 ) >> 16 ) & 0170000;
                if( !N || Record > End - At || word( At + 34 ) || ( Flags & ~0x080e ) ||
                    ( Method != 0 && Method != 8 ) || ( Mode && Mode != 0100000 && Mode != 0040000 ) ||
                    Offset + 30 + N + number( At + 20 ) > Central )
                    return false;
                // 이름 해석과 정렬이 호스트에 따라 달라지는 경우도 일반 경로에서 읽는다.
                const QByteArrayView Raw( At + 46, N );
                const auto Name = Flags & 0x800 ? QString::fromUtf8( Raw ) : QString::fromLocal8Bit( Raw );
                if( ( Flags & 0x800 ? Name.toUtf8() : Name.toLocal8Bit() ) != Raw || Name.contains( QChar::Null ) ||
                    Name.contains( '\\' ) || members_.contains( Name ) )
                    return false;
                const bool Folder = Name.endsWith( '/' );
                if( !Folder && ( Mode == 0040000 || ( number( At + 38 ) & 16 ) ) )
                    return false;
                for( const auto& Part : Name.split( '/' ) )
                    if( Part.startsWith( '.' ) || !Part.compare( "__MACOSX", Qt::CaseInsensitive ) )
                        return false;
                const auto Limit = At + 46 + N + word( At + 30 );
                for( auto Field = At + 46 + N; Field < Limit; )
                {
                    if( Limit - Field < 4 || word( Field + 2 ) > Limit - Field - 4 ||
                        ( word( Field ) != 0x000a && word( Field ) != 0x5455 && word( Field ) != 0xe57a ) )
                        return false;
                    Field += 4 + word( Field + 2 );
                }
                if( I )
                {
                    auto& Prev = members_[Previous];
                    const auto H = Prev.central_.constData();
                    if( Offset < Prev.begin_ + 30 + word( H + 28 ) + number( H + 20 ) )
                        return false;
                    Prev.end_ = Offset;
                }
                else if( Offset )
                    return false;
                members_.insert( Name, { QByteArray( At, Record ), Offset, Central } );
                Previous = Name;
                if( Folder )
                {
                    if( number( At + 24 ) )
                        return false;
                }
                else if( ImageName( Name ) )
                {
                    images_ << Name;
                    Order.Add( Name );
                }
                else if( !Name.compare( "ComicInfo.xml", Qt::CaseInsensitive ) && info_.isEmpty() )
                    info_ = Name;
                else
                    return false;
                At += Record;
            }
            if( At != End || images_.isEmpty() )
                return false;
            std::ranges::stable_sort( images_, [&]( const auto& L, const auto& R ) { return Order.Compare( L, R ) < 0; } );
            return true;
        }

    public:
        template <typename ReadRange>
        bool Read( ZipSample& Result, qint64 Size, const QByteArray& Tail, Stop Token, ReadRange ReadBytes )
        {
            if( !directory( Tail, Size ) )
                return false;
            namespace Z = document::epub::detail;
            // 선택한 항목만 메모리에 하나씩 담고 기존 ZIP 판독기로 로컬 헤더, 길이, CRC를 검증한다.
            const auto Cancel = [Token] { return Token.stop_requested(); };
            const auto Extract = [&]( const QString& Name ) {
                constexpr qint64 Limit = 4 * 1024 * 1024;
                const auto& M = members_.constFind( Name ).value();
                if( M.end_ - M.begin_ > Limit || number( M.central_.constData() + 24 ) > Limit )
                    return QByteArray{};
                auto Bytes = ReadBytes( M.begin_, M.end_ - M.begin_ );
                if( Bytes.size() != M.end_ - M.begin_ )
                    return QByteArray{};
                auto Header = M.central_;
                qToLittleEndian<quint32>( 0, Header.data() + 42 );
                Z::StoredZipWriter One( Cancel );
                One.Append( Bytes, Header );
                Z::Archive Zip( One.Finish(), Cancel, Limit, Z::ZipMode::General );
                return Zip.Read( Name );
            };
            try
            {
                ZipSample Out;
                for( const auto& Name : std::as_const( images_ ) )
                    Out.book_.images_ << comic::BookImage{ Name, number( members_[Name].central_.constData() + 24 ) };
                if( !info_.isEmpty() )
                {
                    const auto Info = Extract( info_ );
                    if( Info.isEmpty() )
                        return false;
                    Out.book_.info_ = comic::ComicInfo::Parse( Info );
                }
                for( const auto Index : SamplePages( images_.size() ) )
                {
                    Check( Token );
                    const auto Bytes = Extract( images_.at( Index ) );
                    if( Bytes.isEmpty() )
                        return false;
                    if( Index )
                        Out.sizes_ << comic::PageSizeOf( Bytes );
                    else if( comic::DecodePage( Bytes, { 64, 64 } ).isNull() )
                        return false;
                }
                Result = std::move( Out );
                return true;
            }
            catch( const Z::Rejected& )
            {
                Check( Token );
                return false;
            }
        }
    };
}
