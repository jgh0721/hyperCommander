#include "stdafx.h"
#include "media.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "networkZip.hpp"
#include "UniqueLibs/comic/comicStore.hpp"
#include "UniqueLibs/comic/comicName.hpp"
#include "UniqueLibs/indexSearchSession.hpp"
/// 공통 라이브러리
#include "commonLibs/document/documentFormatSupport.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
#include <future>
#include <array>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QScopeGuard>

namespace hc::books::detail
{
    bool ImageName( const QString& Path )
    {
        const auto Suffix = QFileInfo( Path ).suffix().toLower().toStdString();
        return std::ranges::find( document::ImageDocumentExtensions, std::string_view( Suffix ) ) !=
               document::ImageDocumentExtensions.end();
    }
    QString Hash( const QByteArray& Data )
    {
        return QString::fromLatin1( QCryptographicHash::hash( Data, QCryptographicHash::Sha256 ).toHex() );
    }
    bool Permitted( const Folder& Root, const QString& Path )
    {
        const auto Base = Key( Root.path_ ), P = Key( Path );
        if( Base == P )
            return true;
        const auto Prefix = Base.endsWith( '/' ) ? Base : Base + '/';
        if( !P.startsWith( Prefix ) )
            return false;
        const auto Relative = P.mid( Prefix.size() );
        if( !Root.recursive_ && Relative.contains( '/' ) )
            return false;
        if( Root.exclusions_.isEmpty() )
            return true;
        for( const auto& Pattern : Root.exclusions_ )
        {
            if( Pattern.isEmpty() )
                continue;
            const auto Filter = Key( Pattern );
            if( QDir::match( Filter, P ) || QDir::match( Filter, Relative ) || P.startsWith( Filter + '/' ) ||
                Relative.startsWith( Filter + '/' ) )
                return false;
            for( const auto& Part : Relative.split( '/' ) )
                if( QDir::match( Filter, Part ) )
                    return false;
        }
        return true;
    }
    namespace
    {
        using Hit = std::function<void( const index::SearchRow& )>;
        bool IndexedFiles( const QString& Scope, Stop Token, const Hit& Add, bool* Searchable = nullptr )
        {
            index::IndexClient Client;
            const auto Stats = Client.Request( index::Message::Stats, {}, 500, Token );
            if( !Stats ||
                !index::VolumeAvailability( QJsonDocument::fromJson( *Stats ).object()["volumes"].toArray(), Scope )
                     .searchable_ )
                return false;
            if( Searchable )
                *Searchable = true;
            index::IndexClient::Connection Connection;
            index::SearchRequest Request{ "<ext:cbz|ext:cbr|ext:cb7|ext:zip|ext:zipx|ext:rar|ext:7z|ext:epub|ext:pdf>",
                                          "syntax", Scope };
            do
            {
                Check( Token );
                const auto Result = index::ReadIndexPage( Connection, Request, Token, Client, Stats );
                if( !Result.page_ )
                    return false;
                const auto& Page = *Result.page_;
                if( Page.approximate_ || ( Request.offset_ && Page.revision_ != Request.revision_ ) )
                    return false;
                Request.revision_ = Page.revision_;
                for( const auto& R : Page.rows_ )
                    Add( R );
                Request.offset_ += quint32( Page.rows_.size() );
                // 권 후보는 첫 페이지부터 쓰고 나머지는 실재 확인용 열거에서 얻는다.
                if( !Scope.isEmpty() || Request.offset_ >= Page.total_ )
                    return true;
                if( Page.rows_.isEmpty() )
                    return false;
            } while( Request.offset_ < 500000 );
            return false;
        }
        QString Identity( const QString& Path, HANDLE Existing = INVALID_HANDLE_VALUE )
        {
            const auto Native = QDir::toNativeSeparators( Path );
            const auto Handle = Existing != INVALID_HANDLE_VALUE ? Existing :
                CreateFileW( reinterpret_cast<LPCWSTR>( Native.utf16() ), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr );
            if( Handle == INVALID_HANDLE_VALUE )
                return {};
            const auto Close = qScopeGuard( [&] {
                if( Existing == INVALID_HANDLE_VALUE )
                    CloseHandle( Handle );
            } );
            // ReFS는 128비트 중 하위 64비트가 서로 다른 파일에서도 같을 수 있다.
            FILE_ID_INFO Info{};
            if( GetFileInformationByHandleEx( Handle, FileIdInfo, &Info, sizeof( Info ) ) )
            {
                const auto& Bytes = Info.FileId.Identifier;
                if( std::ranges::all_of( Bytes, []( auto B ) { return B == 0; } ) ||
                    std::ranges::all_of( Bytes, []( auto B ) { return B == 0xff; } ) )
                    return {};
                auto Id = QByteArray( reinterpret_cast<const char*>( Bytes ), sizeof( Bytes ) ).toHex();
                return QString( "f2:%1:%2" )
                    .arg( Info.VolumeSerialNumber, 16, 16, QChar( '0' ) )
                    .arg( QString::fromLatin1( Id ) );
            }
            // 이 조회를 지원하지 않는 공유에서만 구 형식을 쓴다. 권한 오류 등은 지문으로만 판단한다.
            auto Error = GetLastError();
            if( ( Error != ERROR_INVALID_FUNCTION && Error != ERROR_INVALID_PARAMETER && Error != ERROR_NOT_SUPPORTED &&
                  Error != ERROR_CALL_NOT_IMPLEMENTED && Error != ERROR_INVALID_LEVEL ) ||
                !Remote( Path ) )
                return {};
            BY_HANDLE_FILE_INFORMATION I{};
            if( !GetFileInformationByHandle( Handle, &I ) )
                return {};
            const auto Number = ( quint64( I.nFileIndexHigh ) << 32 ) | I.nFileIndexLow;
            if( !Number || Number == ~quint64( 0 ) )
                return {};
            return QString( "f1:%1:%2" )
                .arg( I.dwVolumeSerialNumber, 8, 16, QChar( '0' ) )
                .arg( Number, 16, 16, QChar( '0' ) );
        }

        constexpr DWORD Recall = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        struct Item
        {
            QString path_, stamp_;
            qint64 size_ = 0, modified_ = 0;
            bool directory_ = false, deferred_ = false;
        };
        struct File
        {
            Item info_;
            QStringList images_;
        };
        qint64 Ticks( FILETIME Value )
        {
            return ( qint64( Value.dwHighDateTime ) << 32 ) | Value.dwLowDateTime;
        }
        bool BookFile( const QString& Path )
        {
            const auto Suffix = QFileInfo( Path ).suffix().toLower();
            return Suffix == "pdf" || Suffix == "epub" || comic::MayHoldBook( Path );
        }
        bool Enabled( const QString& Path, const Folder& Root )
        {
            const auto Suffix = QFileInfo( Path ).suffix().toLower();
            if( Suffix == "pdf" )
                return Root.kinds_.contains( Kind::Pdf );
            if( Suffix == "epub" )
                return Root.kinds_.contains( Kind::Epub );
            return Root.kinds_.contains( Kind::Comic ) || Root.kinds_.contains( Kind::Webtoon );
        }
        bool Denied( DWORD Code )
        {
            return Code == ERROR_ACCESS_DENIED || Code == ERROR_SHARING_VIOLATION || Code == ERROR_LOCK_VIOLATION;
        }
        bool Offline( DWORD Code )
        {
            return Code == ERROR_PATH_NOT_FOUND || Code == ERROR_FILE_NOT_FOUND || Code == ERROR_INVALID_DRIVE ||
                   Code == ERROR_NOT_READY || Code == ERROR_BAD_NETPATH || Code == ERROR_BAD_NET_NAME ||
                   Code == ERROR_NETWORK_UNREACHABLE || Code == ERROR_NETWORK_BUSY || Code == ERROR_NETNAME_DELETED ||
                   Code == ERROR_SEM_TIMEOUT || Code == ERROR_UNEXP_NET_ERR || Code == ERROR_CONNECTION_UNAVAIL ||
                   Code == ERROR_NOT_CONNECTED || Code == ERROR_CONNECTION_ABORTED;
        }
        // 크기와 시각을 검색 결과에서 그대로 가져온다. 네트워크에서는 stat도 왕복 한 번이다.
        DWORD Children( const Item& Parent, QList<Item>& Items, Stop Token, const Hook& Options, bool& Unsafe )
        {
            if( Options && Options->openFolder_ )
                if( auto Error = Options->openFolder_( Parent.path_ ) )
                    return Error;
            Check( Token );
            const auto Glob = QDir::toNativeSeparators( QDir( Parent.path_ ).filePath( "*" ) );
            WIN32_FIND_DATAW Data{};
            auto Search = FindFirstFileExW( reinterpret_cast<LPCWSTR>( Glob.utf16() ), FindExInfoBasic, &Data,
                                            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH );
            if( Search == INVALID_HANDLE_VALUE )
            {
                const auto Error = GetLastError();
                if( Error == ERROR_FILE_NOT_FOUND && QFileInfo( Parent.path_ ).isDir() )
                    return ERROR_SUCCESS;
                return Error;
            }
            auto Close = qScopeGuard( [&] { FindClose( Search ); } );
            do
            {
                Check( Token );
                auto Name = QString::fromWCharArray( Data.cFileName );
                if( Name == "." || Name == ".." || Name == "__MACOSX" )
                    continue;
                Item Child;
                Child.path_ = QDir( Parent.path_ ).filePath( Name );
                const auto Attr = Options && Options->attributes_
                                      ? Options->attributes_( Child.path_, Data.dwFileAttributes )
                                      : Data.dwFileAttributes;
                if( !FollowEntry( Attr, Data.dwReserved0 ) )
                {
                    if( ImageName( Name ) || !Name.compare( "ComicInfo.xml", Qt::CaseInsensitive ) )
                        Unsafe = true;
                    continue;
                }
                Child.directory_ = bool( Attr & FILE_ATTRIBUTE_DIRECTORY );
                Child.deferred_ = bool( Attr & Recall );
                Child.size_ = ( qint64( Data.nFileSizeHigh ) << 32 ) | Data.nFileSizeLow;
                const auto Modified = Ticks( Data.ftLastWriteTime );
                Child.modified_ = Modified / 10000 - 11644473600000LL;
                Child.stamp_ = QString::number( Child.size_ ) + ":" + QString::number( Modified ) + ":" +
                               QString::number( Ticks( Data.ftCreationTime ) ) + ( Child.deferred_ ? ":cloud" : "" );
                Items << std::move( Child );
            } while( FindNextFileW( Search, &Data ) );
            const auto Error = GetLastError();
            return Error == ERROR_NO_MORE_FILES ? ERROR_SUCCESS : Error;
        }
        using Visit = std::function<void( QList<File>&, const QStringList& )>;
        void Enumerate( const Folder& Root, Stop Token, const Hook& Options, QSet<QString>& Skipped, const Visit& Each )
        {
            Require( QDir::isAbsolutePath( Root.path_ ) && !Root.path_.contains( QChar::Null ), "folder-path" );
            const auto Base = QDir::cleanPath( QDir::fromNativeSeparators( Root.path_ ) );
            if( Reparse( Base ) )
            {
                WIN32_FIND_DATAW Data{};
                const auto Native = QDir::toNativeSeparators( Base );
                const auto Handle = FindFirstFileW( reinterpret_cast<LPCWSTR>( Native.utf16() ), &Data );
                Require( Handle != INVALID_HANDLE_VALUE, "folder-offline" );
                FindClose( Handle );
                Require( FollowEntry( Data.dwFileAttributes, Data.dwReserved0 ), "folder-reparse" );
            }
            QList<Item> Pending{ Item{ Base } };
            while( !Pending.isEmpty() )
            {
                auto Parent = Pending.takeLast();
                QList<Item> ChildrenFound;
                bool Unsafe = false, OtherBook = false;
                if( auto Code = Children( Parent, ChildrenFound, Token, Options, Unsafe ) )
                {
                    if( Parent.path_ != Base &&
                        ( Denied( Code ) || Code == ERROR_PATH_NOT_FOUND || Code == ERROR_FILE_NOT_FOUND ) )
                    {
                        Skipped.insert( Key( Parent.path_ ) );
                        continue;
                    }
                    throw QString( Offline( Code )  ? "folder-offline"
                                   : Denied( Code ) ? "folder-access"
                                                    : "folder-incomplete" );
                }
                QList<File> Files;
                QStringList Siblings;
                QMap<QString, Item> Images;
                QHash<QString, Item> Xml;
                for( auto& I : ChildrenFound )
                {
                    Check( Token );
                    const auto Name = QFileInfo( I.path_ ).fileName();
                    bool Allowed = Permitted( Root, I.path_ );
                    if( I.directory_ )
                    {
                        if( Allowed && Root.recursive_ )
                        {
                            if( I.deferred_ )
                                Skipped.insert( Key( I.path_ ) );
                            else
                                Pending << std::move( I );
                        }
                        continue;
                    }
                    if( Name.endsWith( ".xml", Qt::CaseInsensitive ) )
                        Xml.insert( Name.toCaseFolded(), I );
                    if( ImageName( Name ) && !Name.startsWith( '.' ) )
                    {
                        Unsafe |= !Allowed;
                        Images.insert( Name, I );
                    }
                    else if( BookFile( Name ) )
                    {
                        OtherBook = true;
                        if( Allowed && Enabled( Name, Root ) )
                        {
                            Siblings << QFileInfo( Name ).completeBaseName();
                            Files.append( File{ I } );
                        }
                    }
                }
                for( auto& F : Files )
                {
                    const auto Side =
                        Xml.constFind( QFileInfo( F.info_.path_ ).completeBaseName().toCaseFolded() + ".xml" );
                    if( Side != Xml.end() )
                    {
                        F.info_.stamp_ += ":" + Side->stamp_;
                        F.info_.deferred_ |= Side->deferred_;
                    }
                }
                const auto Meta = Xml.constFind( "comicinfo.xml" );
                if( !OtherBook && !Unsafe && !Images.isEmpty() && ( Images.size() >= 3 || Meta != Xml.end() ) &&
                    ( Root.kinds_.contains( Kind::Comic ) || Root.kinds_.contains( Kind::Webtoon ) ) )
                {
                    File F{ Parent };
                    F.info_.directory_ = true;
                    QByteArray Stamp;
                    F.info_.size_ = 0;
                    if( Meta != Xml.end() )
                    {
                        Stamp += Meta->stamp_.toUtf8();
                        F.info_.deferred_ |= Meta->deferred_;
                    }
                    for( auto It = Images.cbegin(); It != Images.cend(); ++It )
                    {
                        F.info_.deferred_ |= It->deferred_;
                        F.info_.size_ += It->size_;
                        F.images_ << It->path_;
                        Stamp += It.key().toUtf8() + ":" + It->stamp_.toUtf8() + "\n";
                    }
                    F.info_.stamp_ = "folder:" + Hash( Stamp );
                    Files << std::move( F );
                }
                if( !Files.isEmpty() )
                    Each( Files, Siblings );
            }
        }
        // 이미 읽은 지문 구간을 압축 목록과 표본 판독에도 쓴다. 쓰기를 공유하지 않아
        // 파일 번호, 지문, 이미지가 모두 같은 파일 버전에서 나온다. 삭제와 이름 바꾸기는 막지 않는다.
        class ZipInput
        {
            HANDLE file_;
            Stop token_;
            QList<QPair<qint64, QByteArray>> ranges_;

        public:
            ZipInput( const QString& Path, Stop Token ) : token_( Token )
            {
                const auto Native = QDir::toNativeSeparators( Path );
                file_ = CreateFileW( reinterpret_cast<LPCWSTR>( Native.utf16() ), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED | FILE_FLAG_RANDOM_ACCESS, nullptr );
            }
            ~ZipInput()
            {
                if( file_ != INVALID_HANDLE_VALUE )
                    CloseHandle( file_ );
            }
            Q_DISABLE_COPY( ZipInput )
            HANDLE Handle() const { return file_; }
            bool IsZip() const { return ranges_.first().second.startsWith( "PK\x03\x04" ); }
            const QByteArray& Tail() const { return ranges_.last().second; }
            QByteArray Read( qint64 Offset, qint64 Length, bool Save = false )
            {
                QByteArray Out;
                Out.reserve( Length );
                while( Out.size() < Length )
                {
                    Check( token_ );
                    const auto Start = Offset + Out.size();
                    auto End = Offset + Length;
                    for( const auto& [At, Bytes] : std::as_const( ranges_ ) )
                    {
                        if( At > Start )
                            End = qMin( End, At );
                        else if( Start < At + Bytes.size() )
                        {
                            Out.append( Bytes.constData() + ( Start - At ), qMin( End - Start, At + Bytes.size() - Start ) );
                            End = Start;
                            break;
                        }
                    }
                    if( Start == End )
                        continue;
                    OVERLAPPED Op{};
                    Op.Offset = DWORD( Start );
                    Op.OffsetHigh = DWORD( Start >> 32 );
                    DWORD Done = 0;
                    auto Part = DWORD( qMin<qint64>( End - Start, 512 * 1024 ) );
                    const auto Before = Out.size();
                    Out.resize( Before + Part );
                    if( !ReadFile( file_, Out.data() + Before, Part, &Done, &Op ) )
                    {
                        if( GetLastError() != ERROR_IO_PENDING )
                            return {};
                        QElapsedTimer Time;
                        Time.start();
                        while( !GetOverlappedResultEx( file_, &Op, &Done, 25, FALSE ) )
                        {
                            if( GetLastError() != WAIT_TIMEOUT )
                                return {};
                            if( token_.stop_requested() || Time.elapsed() >= 20000 )
                            {
                                CancelIoEx( file_, &Op );
                                GetOverlappedResult( file_, &Op, &Done, TRUE );
                                Check( token_ );
                                return {};
                            }
                        }
                    }
                    if( Done != Part )
                        return {};
                }
                if( Save )
                    ranges_.append( { Offset, Out } );
                return Out;
            }
        };

        QString SampleHash( const QStringList& Files, Stop Token, qint64* Read, ZipInput* Input = nullptr,
                            qint64 Size = 0 )
        {
            // 표본 지문은 전체 파일로 계산하는 예전 EPUB 상태 키와 형식부터 구분한다.
            constexpr qint64 Piece = 64 * 1024;
            if( Files.isEmpty() )
                return {};
            QCryptographicHash H( QCryptographicHash::Sha256 );
            H.addData( QByteArray::number( Files.size() ) + ":" );
            QFile File;
            for( int I = 0; I < 3; ++I )
            {
                Check( Token );
                const auto At = I * ( Files.size() - 1 ) / 2;
                if( !Input && ( File.fileName() != Files.at( At ) || !File.isOpen() ) )
                {
                    File.close();
                    File.setFileName( Files.at( At ) );
                    if( !File.open( QIODevice::ReadOnly | QIODevice::Unbuffered ) )
                        return {};
                    Size = File.size();
                    if( Size < 0 )
                        return {};
                }
                H.addData( QByteArray::number( Size ) + ":" );
                auto Offset = qMax( 0LL, Size - Piece ) * I / 2;
                auto Length = qMin( Piece, Size );
                if( Files.size() == 1 && Size <= Piece * 3 )
                {
                    Offset = 0;
                    Length = Size;
                }
                if( !Input && !File.seek( Offset ) )
                    return {};
                const auto Bytes = Input ? Input->Read( Offset, Length, true ) : File.read( Length );
                if( Bytes.size() != Length )
                    return {};
                if( Read )
                    *Read += Bytes.size();
                H.addData( Bytes );
                if( Files.size() == 1 && Size <= Piece * 3 )
                    break;
            }
            return "s1:" + QString::fromLatin1( H.result().toHex() );
        }

        bool ZipFile( const File& F )
        {
            const auto& P = F.info_.path_;
            return !F.info_.directory_ && !F.info_.deferred_ &&
                   ( P.endsWith( ".zip", Qt::CaseInsensitive ) || P.endsWith( ".cbz", Qt::CaseInsensitive ) );
        }

        bool Unchanged( const File& F, const Folder& Root, const Entry& Old )
        {
            return !Old.stamp_.isEmpty() && Old.stamp_ == F.info_.stamp_ && F.info_.path_ == Old.volume_.path_ &&
                   Old.volume_.folder_ == Key( Root.path_ );
        }

        Entry Describe( const File& F, const Folder& Root, const Entry& Old, Stop Token, const Hook& Options,
                        ZipSample* Preview = nullptr )
        {
            Entry E;
            auto& V = E.volume_;
            V.folder_ = Root.path_;
            V.path_ = F.info_.path_;
            V.bytes_ = F.info_.size_;
            V.modifiedMs_ = F.info_.modified_;
            E.directory_ = F.info_.directory_;
            E.deferred_ = F.info_.deferred_;
            E.stamp_ = F.info_.stamp_;
            if( Unchanged( F, Root, Old ) )
            {
                E.unchanged_ = true;
                V.kind_ = Old.volume_.kind_;
                E.fileKey_ = Old.fileKey_;
                E.fingerprint_ = Old.fingerprint_;
                E.work_ = Old.work_;
            }
            else if( !E.deferred_ )
            {
                if( Options && Options->fileId_ )
                    Options->fileId_( V.path_ );
                Check( Token );
                if( Preview && V.bytes_ > 0 && V.bytes_ < 0xffffffffLL )
                {
                    ZipInput Input( V.path_, Token );
                    Check( Token );
                    BY_HANDLE_FILE_INFORMATION Info{};
                    if( Input.Handle() != INVALID_HANDLE_VALUE && GetFileInformationByHandle( Input.Handle(), &Info ) &&
                        !( Info.dwFileAttributes & ( FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT ) ) &&
                        !Info.nFileSizeHigh && Info.nFileSizeLow == V.bytes_ &&
                        Ticks( Info.ftLastWriteTime ) / 10000 - 11644473600000LL == V.modifiedMs_ )
                    {
                        E.fileKey_ = Identity( V.path_, Input.Handle() );
                        E.fingerprint_ = SampleHash( { V.path_ }, Token, nullptr, &Input, V.bytes_ );
                        if( !E.fingerprint_.isEmpty() )
                        {
                            const auto Range = [&]( qint64 At, qint64 Size ) { return Input.Read( At, Size ); };
                            const bool Done = Input.IsZip() &&
                                              NetworkZip().Read( *Preview, V.bytes_, Input.Tail(), Token, Range );
                            if( Done && Options && Options->networkZip_ )
                                Options->networkZip_();
                            return E;
                        }
                    }
                    Check( Token );
                }
                E.fileKey_ = Identity( V.path_ );
                E.fingerprint_ = Fingerprint( E.directory_ ? F.images_ : QStringList{ V.path_ }, Token );
            }
            return E;
        }
    }
    bool FollowEntry( unsigned long Attributes, unsigned long Tag )
    {
        return !( Attributes & FILE_ATTRIBUTE_REPARSE_POINT ) || !IsReparseTagNameSurrogate( Tag );
    }
    QString Fingerprint( const QStringList& Files, Stop Token, qint64* Read )
    {
        return SampleHash( Files, Token, Read );
    }

    QList<FolderSuggestion> RankSuggestions( const QList<Hint>& Rows, Stop Token )
    {
        QHash<QString, FolderSuggestion> Hits;
        QHash<QString, QSet<QString>> Children;
        QSet<QString> Comics;
        const QStringList ComicTypes = { "cbz", "cb7", "cbr" };
        const QStringList Archives = { "zip", "zipx", "rar", "7z" };
        const QStringList Ignore = {
            "windows",      "program files", "program files (x86)",       "programdata", "appdata",
            "$recycle.bin", "recycler",      "system volume information", "recycled",    "$windows.~bt",
            "$windows.~ws" };
        for( const auto& R : Rows )
        {
            Check( Token );
            const QFileInfo I( R.path_ );
            if( ComicTypes.contains( I.suffix().toLower() ) )
                Comics.insert( Key( I.path() ) );
        }
        for( const auto& Row : Rows )
        {
            Check( Token );
            const auto Clean = QDir::cleanPath( QDir::fromNativeSeparators( Row.path_ ) );
            const auto Parts = Clean.split( '/' );
            const int Count = Parts.value( 1 ).compare( "Users", Qt::CaseInsensitive ) == 0 ? 4 : 2;
            if( Parts.size() <= Count || !Parts.first().endsWith( ':' ) )
                continue;
            if( std::ranges::any_of( Parts,
                                     [&]( const auto& Part ) { return Ignore.contains( Part.toCaseFolded() ); } ) )
                continue;
            const QFileInfo Info( Clean );
            const auto Ext = Info.suffix().toLower();
            if( Archives.contains( Ext ) )
            {
                if( !comic::MayHoldBook( Clean ) )
                    continue;
                if( !Comics.contains( Key( Info.path() ) ) )
                {
                    const auto N = comic::ParseComicName( Info.completeBaseName() );
                    if( N.unmarked_ || ( !N.volume_ && N.number_.isEmpty() ) )
                        continue;
                }
            }
            else if( !ComicTypes.contains( Ext ) && Ext != "pdf" && Ext != "epub" )
                continue;
            const auto Dir = Parts.mid( 0, Count ).join( '/' );
            auto& S = Hits[Dir.toCaseFolded()];
            S.folder_.path_ = Dir;
            S.bytes_ += Row.bytes_;
            if( Ext == "pdf" )
                ++S.pdfs_;
            else if( Ext == "epub" )
                ++S.epubs_;
            else
                ++S.comics_;
            if( Parts.size() > Count + 1 )
            {
                auto& Seen = Children[Dir.toCaseFolded()];
                Seen.insert( Parts[Count].toCaseFolded() );
                S.subfolders_ = int( Seen.size() );
            }
        }
        auto Out = Hits.values();
        std::sort( Out.begin(), Out.end(), []( const auto& A, const auto& B ) {
            const auto Left = A.comics_ + A.epubs_ + A.pdfs_, Right = B.comics_ + B.epubs_ + B.pdfs_;
            return Left != Right ? Left > Right : A.folder_.path_ < B.folder_.path_;
        } );
        return Out.mid( 0, 8 );
    }
    QList<FolderSuggestion> Suggest( Stop Token )
    {
        QList<Hint> Rows;
        IndexedFiles( {}, Token, [&]( const index::SearchRow& R ) { Rows.append( { R.path_, qint64( R.size_ ) } ); } );
        return RankSuggestions( Rows, Token );
    }
    ScanResult Discover( const Folder& Root, const Paths& Locations, const Known& Previous, Stop Token, Progress Notify,
                         BatchReady Commit, bool Import, const Hook& Options )
    {
        ScanResult Out;
        auto& S = Out.status_;
        S.folder_ = Root.path_;
        S.running_ = true;
        Notify( S );
        const auto Base = Key( Root.path_ );
        QElapsedTimer Timer, LastCommit;
        Timer.start();
        LastCommit.start();
        QSet<QString> Seen, Skipped, Groups, Hints, OldKeys, Matches;
        QStringList EpubFiles;
        for( const auto& E : Previous )
        {
            if( !E.fileKey_.isEmpty() )
                OldKeys.insert( E.fileKey_ );
            if( !E.fingerprint_.isEmpty() )
                OldKeys.insert( E.fingerprint_ );
        }
        const bool Network = Options && Options->network_ ? Options->network_( Root.path_ ) : Remote( Root.path_ );
        if( Locations.useIndexer_ && !Network )
            IndexedFiles(
                Root.path_, Token,
                [&]( const auto& R ) {
                    if( Permitted( Root, R.path_ ) )
                        Hints.insert( Key( R.path_ ) );
                    S.found_ = int( Hints.size() );
                    if( Timer.elapsed() > 150 )
                    {
                        Notify( S );
                        Timer.restart();
                    }
                },
                &S.indexed_ );
        if( S.indexed_ )
            Notify( S );
        Backend Reader;
        QList<Entry> Pending;
        bool First = true;
        int Count = 0;
        auto Flush = [&] {
            if( !Commit || Pending.isEmpty() )
                return;
            ScanResult Part;
            Part.status_ = S;
            Part.entries_.swap( Pending );
            Commit( std::move( Part ) );
            First = false;
            LastCommit.restart();
        };
        // 폴더 단위로 열거 직후 판독한다. 이동 후보만 전체 경로와 중복 지문을 확인할 때까지 남긴다.
        Enumerate( Root, Token, Options, Skipped, [&]( QList<File>& Files, const QStringList& Siblings ) {
            Count += int( Files.size() );
            S.found_ = qMax( int( Hints.size() ), Count );
            if( S.indexed_ )
                std::stable_partition( Files.begin(), Files.end(),
                                       [&]( const File& F ) { return Hints.contains( Key( F.info_.path_ ) ); } );
            // 결과를 꺼내는 순서는 열거 순서다. 네트워크의 새 ZIP만 미리 읽고
            // 변경 없는 권, 폴더, 로컬 파일에는 병렬 작업을 만들지 않는다.
            using Result = std::optional<Entry>;
            const auto Read = [&]( const File& F, Backend& Decoder, ZipSample* Preview ) -> Result {
                Check( Token );
                auto E = Describe( F, Root, Previous.value( Key( F.info_.path_ ) ), Token, Options, Preview );
                if( !E.unchanged_ && !Inspect( E, Siblings, Token, Decoder, Options,
                                               Preview && !Preview->book_.images_.isEmpty() ? Preview : nullptr ) )
                    return {};
                return E;
            };
            constexpr qsizetype Width = 4;
            std::array<std::future<Result>, Width> Queue;
            qsizetype Next = 0;
            for( qsizetype I = 0; I < Files.size(); ++I )
            {
                Check( Token );
                while( Network && Next < Files.size() && Next < I + Width )
                {
                    const auto Index = Next++;
                    const auto& F = Files.at( Index );
                    if( !ZipFile( F ) || Unchanged( F, Root, Previous.value( Key( F.info_.path_ ) ) ) )
                        continue;
                    // 끊긴 공유에서는 파일 열기가 멎을 수 있다. 취소는 화면 스레드에서도 오고
                    // CancelSynchronousIo는 그때 부른 쪽까지 멈추므로 쓰지 않는다. 기다리지 않고 버린다.
                    Queue[Index % Width] = std::async( std::launch::async, [&, Index] {
                        const auto Release = qScopeGuard( [&] {
                            if( Options && Options->archiveJob_ )
                                Options->archiveJob_( -1 );
                        } );
                        if( Options && Options->archiveJob_ )
                            Options->archiveJob_( 1 );
                        Backend Own;
                        ZipSample Preview;
                        return Read( Files.at( Index ), Own, &Preview );
                    } );
                }
                auto& Job = Queue[I % Width];
                auto Value = Job.valid() ? Job.get() : Read( Files.at( I ), Reader, nullptr );
                Check( Token );
                if( Value )
                {
                    auto& E = *Value;
                    const auto P = Key( E.volume_.path_ );
                    const auto& V = E.volume_;
                    if( Root.kinds_.contains( V.kind_ ) )
                    {
                        Seen.insert( P );
                        ++S.counts_[V.kind_];
                        Groups.insert( E.unchanged_ ? E.work_ : Group( V ) );
                        S.works_ = int( Groups.size() );
                        if( Import && V.kind_ == Kind::Epub && !E.deferred_ )
                            EpubFiles << V.path_;
                        if( !E.unchanged_ && Commit )
                        {
                            if( !Previous.contains( P ) &&
                                ( OldKeys.contains( E.fileKey_ ) || OldKeys.contains( E.fingerprint_ ) ) )
                            {
                                if( !E.fileKey_.isEmpty() )
                                    Matches.insert( E.fileKey_ );
                                if( !E.fingerprint_.isEmpty() )
                                    Matches.insert( E.fingerprint_ );
                                Out.entries_ << std::move( E );
                            }
                            else
                                Pending << std::move( E );
                        }
                    }
                }
                ++S.processed_;
                if( First || Pending.size() >= 50 || LastCommit.elapsed() >= 2000 )
                    Flush();
                if( Timer.elapsed() > 150 || S.processed_ == 1 )
                {
                    Notify( S );
                    Timer.restart();
                }
            }
        } );
        Check( Token );
        S.found_ = Count;
        if( Import && !EpubFiles.isEmpty() )
        {
            // 오래 걸릴 수 있는 옛 기록 대조 전에 마지막 묶음도 보여 준다.
            Flush();
            Out.epubHashes_ = History( Locations, EpubFiles, Token );
        }
        for( auto I = Previous.begin(); I != Previous.end(); ++I )
        {
            if( Seen.contains( I.key() ) )
                continue;
            Check( Token );
            if( I->volume_.folder_ == Base )
            {
                if( std::ranges::any_of( Skipped, [&]( const auto& Dir ) {
                        return I.key() == Dir || I.key().startsWith( Dir + '/' );
                    } ) )
                    continue;
                if( I->volume_.availability_ != Availability::Missing )
                    Out.missing_[I.key()] = I->volume_.id_;
            }
            if( !Matches.contains( I->fileKey_ ) && !Matches.contains( I->fingerprint_ ) )
                continue;
            // 다른 공유의 원본 확인이 현재 폴더의 완료를 막지 않게 한다.
            if( I->volume_.folder_ != Base && Remote( I->volume_.path_ ) )
            {
                if( I->volume_.availability_ == Availability::Missing )
                    Out.absent_.insert( I.key() );
                continue;
            }
            const auto P = QDir::toNativeSeparators( I->volume_.path_ );
            if( GetFileAttributesW( reinterpret_cast<LPCWSTR>( P.utf16() ) ) == INVALID_FILE_ATTRIBUTES &&
                ( GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ) )
                Out.absent_.insert( I.key() );
        }
        auto NativeRoot = QDir::toNativeSeparators( Root.path_ );
        auto Attr = GetFileAttributesW( reinterpret_cast<LPCWSTR>( NativeRoot.utf16() ) );
        auto Error = GetLastError();
        // 공유 루트 자체는 GetFileAttributes가 지원하지 않아 목록으로 다시 확인한다.
        if( Attr == INVALID_FILE_ATTRIBUTES && Base.startsWith( "//" ) && Base.count( '/' ) == 3 )
        {
            WIN32_FIND_DATAW Data{};
            auto Search = QDir::toNativeSeparators( QDir( Root.path_ ).filePath( "*" ) );
            auto Handle = FindFirstFileW( reinterpret_cast<LPCWSTR>( Search.utf16() ), &Data );
            Error = GetLastError();
            if( Handle != INVALID_HANDLE_VALUE || Error == ERROR_FILE_NOT_FOUND )
            {
                if( Handle != INVALID_HANDLE_VALUE )
                    FindClose( Handle );
                Attr = FILE_ATTRIBUTE_DIRECTORY;
            }
        }
        if( Attr == INVALID_FILE_ATTRIBUTES )
        {
            throw QString( Offline( Error )  ? "folder-offline"
                           : Denied( Error ) ? "folder-access"
                                             : "folder-incomplete" );
        }
        Require( Attr & FILE_ATTRIBUTE_DIRECTORY, "folder-incomplete" );
        Out.entries_ += std::move( Pending );
        S.running_ = false;
        return Out;
    }
    Entry Locate( const Entry& Previous, const QString& Path, const Settings& Scope, Stop Token )
    {
        QList<Entry> ById, ByHash;
        QSet<QString> Seen, Skipped;
        Backend Reader;
        for( const auto& Root : Scope.folders_ )
        {
            if( !Path.isEmpty() && !Permitted( Root, Path ) )
                continue;
            try
            {
                Enumerate( Root, Token, {}, Skipped, [&]( QList<File>& Files, const QStringList& Siblings ) {
                    for( const auto& F : std::as_const( Files ) )
                    {
                        Check( Token );
                        auto P = Key( F.info_.path_ );
                        if( Seen.contains( P ) || F.info_.deferred_ || ( !Path.isEmpty() && Key( Path ) != P ) )
                            continue;
                        Seen.insert( P );
                        if( Path.isEmpty() && F.info_.size_ != Previous.volume_.bytes_ &&
                            ( Previous.fileKey_.isEmpty() || Identity( F.info_.path_ ) != Previous.fileKey_ ) )
                            continue;
                        auto E = Describe( F, Root, {}, Token, {} );
                        const bool Same = !E.fileKey_.isEmpty() && E.fileKey_ == Previous.fileKey_;
                        if( Path.isEmpty() && !Same &&
                            ( E.fingerprint_.isEmpty() || E.fingerprint_ != Previous.fingerprint_ ) )
                            continue;
                        if( !Inspect( E, Siblings, Token, Reader, {} ) || !Root.kinds_.contains( E.volume_.kind_ ) )
                            continue;
                        E.volume_.id_ = Previous.volume_.id_;
                        E.oldPath_ = Previous.volume_.path_;
                        ( Same ? ById : ByHash ) << E;
                    }
                } );
            }
            catch( const QString& )
            {
                Check( Token );
            }
        }
        auto& Matches = ById.isEmpty() ? ByHash : ById;
        Require( !Matches.isEmpty(), "relocate-not-found" );
        Require( Matches.size() == 1, "relocate-ambiguous" );
        return Matches.first();
    }
}
