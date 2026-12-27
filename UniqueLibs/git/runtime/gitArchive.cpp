#include "stdafx.h"
#include "gitArchive.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <zlib.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::runtime
{
namespace
{
    // 두 배포판의 이름은 ASCII다. Windows 장치명, 짧은 이름 별칭, 다른 구분자나 스트림은 받지 않는다.
    bool validName( QByteArrayView Path )
    {
        if( Path.isEmpty() || Path.size() > 240 ) return false;
        static const QRegularExpression Segment( R"(\A[A-Za-z0-9_+.-]+\z)" );
        static const QRegularExpression Device( R"(\A(?:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|\z))",
                                                 QRegularExpression::CaseInsensitiveOption );
        for( const auto& Name : QString::fromLatin1( Path ).split( '/' ) )
            if( Name.endsWith( '.' ) || !Segment.match( Name ).hasMatch() || Device.match( Name ).hasMatch() ) return false;
        return true;
    }

    bool expand( QByteArrayView Input, quint16 Method, quint32 Size, quint32 Crc, QByteArray& Output )
    {
        if( Method == 0 )
        {
            if( Input.size() != Size ) return false;
            Output = Input.toByteArray();
        }
        else
        {
            // uvDownloader와 같은 raw deflate. 남은 입력과 빈 항목도 검사한다.
            Output.resize( Size + 1 );
            z_stream Stream{};
            if( inflateInit2( &Stream, -MAX_WBITS ) != Z_OK ) return false;
            Stream.next_in = reinterpret_cast<Bytef*>( const_cast<char*>( Input.data() ) );
            Stream.avail_in = uInt( Input.size() );
            Stream.next_out = reinterpret_cast<Bytef*>( Output.data() );
            Stream.avail_out = Size + 1;
            const bool Complete = inflate( &Stream, Z_FINISH ) == Z_STREAM_END && Stream.total_out == Size && !Stream.avail_in;
            inflateEnd( &Stream );
            if( !Complete ) return false;
            Output.resize( Size );
        }
        return crc32( 0, reinterpret_cast<const Bytef*>( Output.constData() ), Size ) == Crc;
    }
}

RuntimeError Extract( const QByteArray& Archive, const QString& Folder, int ExpectedFiles, const std::atomic_bool& Cancel )
{
    constexpr auto Bad = RuntimeError::Mismatch;
    constexpr qsizetype MaxFile = 64 * 1024 * 1024, MaxTotal = 192 * 1024 * 1024;
    const QByteArrayView Zip( Archive );
    auto U16 = [&]( qsizetype At ) { return qFromLittleEndian<quint16>( Zip.data() + At ); };
    auto U32 = [&]( qsizetype At ) { return qFromLittleEndian<quint32>( Zip.data() + At ); };

    // ZIP32 단일 디스크. 끝 레코드와 중앙 목록 크기가 정확히 맞아야 한다.
    qsizetype End = Zip.size() - 22;
    const auto First = qMax<qsizetype>( 0, End - 65535 );
    while( End >= First && ( U32( End ) != 0x06054b50 || End + 22 + U16( End + 20 ) != Zip.size() ) ) --End;
    if( End < First || U32( End + 4 ) != 0 ) return Bad;
    const int Entries = U16( End + 10 );
    const qsizetype Central = U32( End + 16 );
    if( !Entries || Entries > 1024 || U16( End + 8 ) != Entries || Central + U32( End + 12 ) != End ) return Bad;
    const QDir Root( Folder );
    if( !Root.exists() || !Root.isEmpty( QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot ) ) return RuntimeError::Disk;
    qsizetype At = Central, Total = 0;
    QSet<QByteArray> Seen;
    int Files = 0;
    for( int Index = 0; Index < Entries; ++Index )
    {
        if( Cancel ) return RuntimeError::Cancelled;
        if( At + 46 > End || U32( At ) != 0x02014b50 || U16( At + 34 ) ) return Bad;
        const auto Flags = U16( At + 8 ), Method = U16( At + 10 ), Length = U16( At + 28 );
        const auto Crc = U32( At + 16 ), Packed = U32( At + 20 ), Size = U32( At + 24 ), Attributes = U32( At + 38 );
        const qsizetype Local = U32( At + 42 );
        const auto Next = At + 46 + Length + U16( At + 30 ) + U16( At + 32 );
        if( Next > End || ( Flags & ~0x080e ) || ( Method != 0 && Method != 8 )
            || Size > MaxFile || ( Total += Size ) > MaxTotal || Local + 30 > Central ) return Bad;
        const auto Raw = Zip.sliced( At + 46, Length );
        const bool Directory = Raw.endsWith( '/' );
        const auto Name = Directory ? Raw.chopped( 1 ) : Raw;
        const auto Type = Attributes >> 28;
        if( !validName( Name ) || ( Type && Type != ( Directory ? 4u : 8u ) ) || ( Attributes & 0x400 )
            || ( Directory && ( Size || Packed ) ) || ( !Directory && ( Attributes & 0x10 ) ) ) return Bad;
        const auto Key = Name.toByteArray().toLower();
        if( Seen.contains( Key ) ) return Bad;
        Seen.insert( Key );

        // LFS는 데이터 뒤에 크기를 기록한다. 둘 다 중앙 목록을 기준으로 경계를 확인한다.
        const auto Data = Local + 30 + Length + U16( Local + 28 );
        if( U32( Local ) != 0x04034b50 || U16( Local + 6 ) != Flags || U16( Local + 8 ) != Method
            || U16( Local + 26 ) != Length || Data + Packed > Central || Zip.sliced( Local + 30, Length ) != Raw ) return Bad;
        auto Record = Local + 14;
        if( Flags & 8 )
        {
            Record = Data + Packed;
            if( Record + 12 > Central ) return Bad;
            if( U32( Record ) == 0x08074b50 ) Record += 4;
        }
        if( Record + 12 > Central || U32( Record ) != Crc || U32( Record + 4 ) != Packed || U32( Record + 8 ) != Size ) return Bad;
        At = Next;
        QByteArray Bytes;
        if( !expand( Zip.sliced( Data, Packed ), Method, Size, Crc, Bytes ) ) return Bad;
        const auto Path = Root.filePath( QString::fromLatin1( Name ) );
        if( !QDir().mkpath( Directory ? Path : QFileInfo( Path ).absolutePath() ) ) return RuntimeError::Disk;
        if( Directory ) continue;
        QFile File( Path );
        if( !File.open( QIODevice::WriteOnly | QIODevice::NewOnly ) || File.write( Bytes ) != Size || !File.flush() ) return RuntimeError::Disk;
        ++Files;
    }
    return At == End && Files == ExpectedFiles ? RuntimeError::None : Bad;
}
}
