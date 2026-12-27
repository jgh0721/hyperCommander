#include "stdafx.h"
#include "diffEngine.hpp"

/// 모듈

/// UIs
#include "diffSyntax.hpp"
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QScopeGuard>
#include <algorithm>
#include <atomic>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY( gitDiffLog, "hc.git.diff" )

namespace hc::git::ui
{
    namespace
    {
        storage::Error failure( const char* Code, const storage::ErrorCategory Category = storage::ErrorCategory::Internal )
        {
            storage::Error Result; Result.category_ = Category; Result.code_ = Code; return Result;
        }

        // 한도를 넘는 파일은 내용을 읽지 않으므로 종류를 이름으로만 안다.
        Obstacle large( const QString& Path )
        {
            static const auto Formats = QImageReader::supportedImageFormats();
            return Formats.contains( QFileInfo( Path ).suffix().toLower().toLatin1() ) ? Obstacle::Image : Obstacle::TooLarge;
        }

        // 다른 프로그램이 쓰는 중이어도 읽고, 읽는 동안 저장 · 이름 변경 · 삭제를 막지 않는다.
        // 네트워크 드라이브가 답하지 않을 때에도 취소와 기한이 듣도록 겹친 입출력으로 읽는다. 앱을 끝낼 때 이 읽기를 기다리기 때문이다.
        Result<QByteArray> readWork( const QString& Path, qint64& Size, bool& Exists, const OperationContext& Context )
        {
            const auto Native = QStringLiteral( "\\\\?\\" ) + QDir::toNativeSeparators( Path );
            const auto Handle = CreateFileW( reinterpret_cast<LPCWSTR>( ( Path.startsWith( QStringLiteral( "//" ) ) || Path.startsWith( QStringLiteral( "\\\\" ) ) ? QDir::toNativeSeparators( Path ) : Native ).utf16() ),
                GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OVERLAPPED, nullptr );
            if( Handle == INVALID_HANDLE_VALUE ) {
                const auto Code = GetLastError();
                if( Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND ) { Exists = false; return QByteArray(); }
                return failure( Code == ERROR_SHARING_VIOLATION ? "win32.32" : "win32.5", storage::ErrorCategory::AccessDenied );
            }
            const auto Close = qScopeGuard( [Handle] { CloseHandle( Handle ); } );
            LARGE_INTEGER Length{}; GetFileSizeEx( Handle, &Length );
            Exists = true; Size = Length.QuadPart;
            QByteArray Bytes;
            if( Size > DiffLimit ) return Bytes;
            const auto Ready = CreateEventW( nullptr, TRUE, FALSE, nullptr ), Stopped = CreateEventW( nullptr, TRUE, FALSE, nullptr );
            const auto Free = qScopeGuard( [Ready, Stopped] { if( Ready ) CloseHandle( Ready ); if( Stopped ) CloseHandle( Stopped ); } );
            if( !Ready || !Stopped ) return failure( "win32.read" );
            const std::stop_callback Watch( Context.stopToken_, [Stopped] { SetEvent( Stopped ); } );
            Bytes.resize( Size );
            for( qsizetype At = 0; At < Bytes.size(); ) {
                OVERLAPPED Io{}; Io.hEvent = Ready; Io.Offset = DWORD( At ); Io.OffsetHigh = DWORD( quint64( At ) >> 32 );
                if( !ReadFile( Handle, Bytes.data() + At, DWORD( qMin<qsizetype>( Bytes.size() - At, 1024 * 1024 ) ), nullptr, &Io ) && GetLastError() != ERROR_IO_PENDING ) {
                    if( GetLastError() == ERROR_HANDLE_EOF ) { Bytes.truncate( At ); break; }
                    return failure( "win32.read" );
                }
                const auto Left = std::chrono::duration_cast<std::chrono::milliseconds>( std::min( Context.deadline_, std::chrono::steady_clock::now() + std::chrono::seconds( 60 ) ) - std::chrono::steady_clock::now() ).count();
                const HANDLE Either[] = { Ready, Stopped };
                const auto Woke = WaitForMultipleObjects( 2, Either, FALSE, DWORD( std::clamp<qint64>( Left, 0, 600000 ) ) );
                DWORD Count = 0;
                if( Woke != WAIT_OBJECT_0 ) {
                    // 커널이 아직 이 버퍼에 쓰고 있을 수 있으므로 취소가 끝난 것까지 확인하고 돌아간다.
                    CancelIoEx( Handle, &Io ); GetOverlappedResult( Handle, &Io, &Count, TRUE );
                    return Context.stopToken_.stop_requested() ? failure( "canceled", storage::ErrorCategory::Cancelled ) : failure( code::TimedOut, storage::ErrorCategory::Unavailable );
                }
                if( !GetOverlappedResult( Handle, &Io, &Count, FALSE ) && GetLastError() != ERROR_HANDLE_EOF ) return failure( "win32.read" );
                if( !Count ) { Bytes.truncate( At ); break; }
                At += Count;
            }
            return Bytes;
        }

        bool binary( const QByteArray& Bytes )
        {
            // UTF-16 은 0 바이트가 많지만 앞에 표식이 있으면 텍스트다. 나머지는 git과 같이 앞 8000 바이트의 0 으로 정한다.
            if( Bytes.startsWith( "\xff\xfe" ) || Bytes.startsWith( "\xfe\xff" ) ) return false;
            return QByteArrayView( Bytes ).first( qMin<qsizetype>( Bytes.size(), 8000 ) ).contains( '\0' );
        }

        // 줄 끝을 \n 하나로 맞추면서 원래의 것을 줄마다 남긴다. 섞인 두 파일은 종류만으로는 같은지 알 수 없다.
        void unify( DiffText& Side, QString& Text )
        {
            std::array<qsizetype, 4> Counts{};
            QChar* To = Text.data(); const QChar* From = To; const QChar* const End = From + Text.size();
            for( ; From < End; ++From ) {
                char Break = 0;
                if( *From == '\n' ) Break = 1;
                else if( *From == '\r' ) { Break = 3; if( From + 1 < End && From[ 1 ] == '\n' ) { Break = 2; ++From; } }
                if( Break ) { Side.breaks_.push_back( Break ); ++Counts[ size_t( Break ) ]; *To++ = '\n'; } else *To++ = *From;
            }
            Text.truncate( To - Text.constData() );
            if( !Text.isEmpty() && !Text.endsWith( '\n' ) ) Side.breaks_.push_back( 0 );
            const auto Kinds = std::ranges::count_if( Counts, []( const qsizetype Count ) { return Count > 0; } );
            Side.ending_ = !Kinds ? QString() : Kinds > 1 ? QStringLiteral( "mixed" ) : Counts[ 2 ] ? QStringLiteral( "CRLF" ) : Counts[ 1 ] ? QStringLiteral( "LF" ) : QStringLiteral( "CR" );
        }

        // 가로 스크롤의 처음 폭. 넓은 글자는 두 칸, 탭은 다음 자리까지로 센다. 글꼴에 따라 더 넓은 줄은 그릴 때 늘린다.
        int columns( const std::string& Text )
        {
            int Widest = 0, Wide = 0, Letters = 0;
            for( const char Letter : Text ) {
                const auto Byte = uchar( Letter );
                if( Byte == '\n' ) { Widest = qMax( Widest, Wide ); Wide = Letters = 0; }
                else if( ( Byte & 0xc0 ) != 0x80 && ++Letters <= LetterLimit ) Wide += Byte == '\t' ? TabLetters - Wide % TabLetters : Byte >= 0xe0 ? 2 : 1;
            }
            return qMax( Widest, Wide );
        }

        // 내용을 채운다. 텍스트가 아니면 그 이유를 돌려준다.
        Obstacle fill( DiffText& Side, const QByteArray& Bytes, const QString& Path, const bool RawPointer, const std::stop_token& Stop )
        {
            if( Side.size_ < 0 ) Side.size_ = Bytes.size();
            if( IsLfsPointer( Bytes ) ) {
                for( const auto& Line : Bytes.split( '\n' ) ) if( Line.startsWith( "size " ) ) Side.lfsSize_ = Line.mid( 5 ).trimmed().toLongLong();
                if( !RawPointer ) return Obstacle::Lfs;
            }
            if( binary( Bytes ) ) {
                QBuffer Source; Source.setData( Bytes ); Source.open( QIODevice::ReadOnly );
                QImageReader Reader( &Source );
                Side.image_ = Reader.size();
                return Reader.canRead() || Side.image_.isValid() ? Obstacle::Image : Obstacle::Binary;
            }
            const auto Decoded = hc::document::DecodeDocumentText( Bytes );
            if( !Decoded.HasValue() ) return Obstacle::Binary;
            Side.encoding_ = Decoded.Value().encoding_; Side.bom_ = Decoded.Value().bom_;
            auto Text = Decoded.Value().text_;
            unify( Side, Text );
            if( Side.breaks_.size() > size_t( DiffLines ) ) return Obstacle::TooManyLines;
            Side.text_ = Text.toUtf8().toStdString();
            Side.starts_.reserve( Side.breaks_.size() );
            if( !Side.text_.empty() ) Side.starts_.push_back( 0 );
            for( size_t At = 0; At + 1 < Side.text_.size(); ++At ) if( Side.text_[ At ] == '\n' ) Side.starts_.push_back( At + 1 );
            Side.columns_ = columns( Side.text_ );
            Side.styles_ = StyleText( Path, Side.text_, Side.starts_, Stop );
            return Obstacle::None;
        }

        bool wordByte( const char Letter ) { return uchar( Letter ) >= 0x80 || std::isalnum( uchar( Letter ) ) || Letter == '_'; }

        // 나란히 놓인 두 줄이 한 줄을 고친 것인지. 낱말의 3분의 1이 같거나 앞뒤가 절반 이상 같으면 그렇다고 본다.
        // 아니면 지운 줄과 넣은 줄로 따로 보인다. 관계없는 두 줄에서 우연히 같은 글자를 짚으면 읽기만 어려워진다.
        bool related( std::string_view Old, std::string_view New )
        {
            const auto trim = []( std::string_view Text ) {
                while( !Text.empty() && ( Text.front() == ' ' || Text.front() == '\t' ) ) Text.remove_prefix( 1 );
                while( !Text.empty() && ( Text.back() == ' ' || Text.back() == '\t' ) ) Text.remove_suffix( 1 );
                return Text;
            };
            Old = trim( Old ); New = trim( New );
            if( Old.empty() || New.empty() ) return Old.empty() == New.empty();
            // 아주 긴 줄은 앞부분만 본다.
            Old = Old.substr( 0, 2000 ); New = New.substr( 0, 2000 );
            size_t Front = 0, Back = 0; const auto Short = qMin( Old.size(), New.size() );
            while( Front < Short && Old[ Front ] == New[ Front ] ) ++Front;
            while( Back < Short - Front && Old[ Old.size() - Back - 1 ] == New[ New.size() - Back - 1 ] ) ++Back;
            if( ( Front + Back ) * 4 >= Old.size() + New.size() ) return true;
            const auto words = []( const std::string_view Text ) {
                std::vector<std::string_view> Result;
                for( size_t At = 0; At < Text.size(); ) {
                    if( !wordByte( Text[ At ] ) ) { ++At; continue; }
                    const auto Begin = At; while( At < Text.size() && wordByte( Text[ At ] ) ) ++At;
                    Result.push_back( Text.substr( Begin, At - Begin ) );
                }
                std::ranges::sort( Result );
                return Result;
            };
            const auto Left = words( Old ), Right = words( New );
            std::vector<std::string_view> Common;
            std::ranges::set_intersection( Left, Right, std::back_inserter( Common ) );
            return !Common.empty() && Common.size() * 6 >= Left.size() + Right.size();
        }

        /// 큰 반복을 그만둔다. 수천 번에 한 번만 확인한다.
        struct Stopped final : std::exception {};
        void checkStop( const std::stop_token& Stop, const size_t Turn ) { if( !( Turn & 0xfff ) && Stop.stop_requested() ) throw Stopped(); }

        // 줄 안의 차이를 낱말 단위로 넓힌다. 이름 하나의 글자 몇 개만 짚으면 무엇이 바뀌었는지 읽기 어렵다.
        void widen( DiffContent& Value, const std::stop_token& Stop )
        {
            std::array<std::vector<int>, 2> Skipped;
            for( const auto& Run : Value.alignment_.Runs() ) {
                if( !Run.changed_ ) continue;
                const auto Pairs = qMin( Run.end_[ 0 ] - Run.begin_[ 0 ], Run.end_[ 1 ] - Run.begin_[ 1 ] );
                for( size_t At = 0; At < Pairs; ++At ) {
                    checkStop( Stop, At );
                    const int Old = int( Run.begin_[ 0 ] + At ), New = int( Run.begin_[ 1 ] + At );
                    if( !related( Value.sides_[ 0 ].Line( Old ), Value.sides_[ 1 ].Line( New ) ) ) { Value.apart_.push_back( Old ); Skipped[ 0 ].push_back( Old ); Skipped[ 1 ].push_back( New ); }
                }
            }
            for( size_t Side = 0; Side < 2; ++Side ) {
                const auto& Source = Value.sides_[ Side ];
                std::vector<hc::compare::ByteRange> Result; size_t Turn = 0;
                for( auto Range : Value.inline_.ranges_[ Side ] ) {
                    checkStop( Stop, Turn++ );
                    const int Line = int( std::ranges::upper_bound( Source.starts_, Range.begin_ ) - Source.starts_.begin() ) - 1;
                    if( Line < 0 || std::ranges::binary_search( Skipped[ Side ], Line ) ) continue;
                    const auto Begin = Source.Start( Line ), End = Begin + Source.Line( Line ).size();
                    while( Range.begin_ > Begin && wordByte( Source.text_[ Range.begin_ ] ) && wordByte( Source.text_[ Range.begin_ - 1 ] ) ) --Range.begin_;
                    while( Range.end_ < End && Range.end_ > Range.begin_ && wordByte( Source.text_[ Range.end_ ] ) && wordByte( Source.text_[ Range.end_ - 1 ] ) ) ++Range.end_;
                    if( !Result.empty() && Range.begin_ <= Result.back().end_ ) Result.back().end_ = qMax( Result.back().end_, Range.end_ ); else Result.push_back( Range );
                }
                Value.inline_.ranges_[ Side ] = std::move( Result );
            }
        }

        // 바뀐 곳을 감싸는 선언 한 줄. 들여쓰지 않은 마지막 줄이라는 git의 기준에서 접근 지정자와 선언문 끝만 뺀다.
        // 구역은 위에서 아래로 오므로 앞 구역이 살펴본 곳까지만 거슬러 올라간다. 구역이 많아도 파일을 한 번 훑는 일이다.
        class Scopes
        {
        public:
            explicit Scopes( const DiffText& Side ) : side_( Side ) {}
            QString At( const int Line )
            {
                for( int Now = Line; Now > seen_; --Now ) {
                    const auto View = side_.Line( Now );
                    if( View.empty() || !( std::isalpha( uchar( View[ 0 ] ) ) || View[ 0 ] == '_' || View[ 0 ] == '$' ) ) continue;
                    auto Text = QString::fromUtf8( View.data(), qsizetype( qMin<size_t>( View.size(), 400 ) ) ).trimmed();
                    if( Text.endsWith( ';' ) || ( Text.endsWith( ':' ) && !Text.contains( ' ' ) ) ) continue;
                    if( const auto Cut = Text.indexOf( QStringLiteral( " : " ) ); Cut > 0 ) Text.truncate( Cut );
                    while( Text.endsWith( '{' ) || Text.endsWith( ' ' ) || Text.endsWith( ':' ) ) Text.chop( 1 );
                    if( !Text.isEmpty() ) { found_ = Text.left( 120 ); break; }
                }
                seen_ = qMax( seen_, Line );
                return found_;
            }
        private:
            const DiffText&     side_;
            int                 seen_ = -1;
            QString             found_;
        };

        // 바뀐 묶음 하나를 읽는 순서로 낸다. 짝은 함께, 짝이 아닌 줄은 모아 두었다가 지운 줄, 넣은 줄 차례로 그 자리에 놓는다.
        template< class Sink >
        void pairs( const hc::compare::AlignmentRun& Run, const std::vector<int>& Apart, std::vector<int>& Gone, std::vector<int>& Come, Sink Put )
        {
            const auto flush = [&] {
                for( const int Line : Gone ) Put( Line, -1 );
                for( const int Line : Come ) Put( -1, Line );
                Gone.clear(); Come.clear();
            };
            const int Left = int( Run.end_[ 0 ] - Run.begin_[ 0 ] ), Right = int( Run.end_[ 1 ] - Run.begin_[ 1 ] );
            for( int At = 0; At < qMax( Left, Right ); ++At ) {
                const int Old = At < Left ? int( Run.begin_[ 0 ] ) + At : -1, New = At < Right ? int( Run.begin_[ 1 ] ) + At : -1;
                if( Old >= 0 && New >= 0 && !std::ranges::binary_search( Apart, Old ) ) { flush(); Put( Old, New ); continue; }
                if( Old >= 0 ) Gone.push_back( Old );
                if( New >= 0 ) Come.push_back( New );
            }
            flush();
        }
    }

    std::string_view DiffText::Line( const int At ) const
    {
        const auto Begin = starts_[ size_t( At ) ];
        auto End = size_t( At ) + 1 < starts_.size() ? starts_[ size_t( At ) + 1 ] : text_.size();
        if( End > Begin && text_[ End - 1 ] == '\n' ) --End;
        return std::string_view( text_ ).substr( Begin, End - Begin );
    }

    std::shared_ptr<const DiffContent> BuildDiff( const DiffRequest& Request, const QJsonObject& Settings, const bool RawPointer, const OperationContext& Context )
    {
        auto Value = std::make_shared<DiffContent>();
        Value->request_ = Request;
        const auto fail = [&]( const storage::Error& Failure ) { Value->obstacle_ = Obstacle::Failed; Value->failure_ = Failure; return Value; };
        const auto Opened = OpenRepository( {}, Request.repository_, Settings, Context );
        Value->trust_ = TrustWatch::Of( Opened );
        if( !Opened.HasValue() ) return fail( Opened.Failure() );
        const auto& Repo = *Opened.Value();
        Value->workTree_ = Repo.Info().workTree_;
        for( int At = 0; At < 2; ++At ) {
            const auto& Asked = At ? Request.new_ : Request.old_;
            auto& Side = Value->sides_[ size_t( At ) ];
            if( Asked.kind_ == DiffSide::Kind::None ) continue;
            Obstacle Found = Obstacle::None;
            if( Asked.kind_ == DiffSide::Kind::WorkFile ) {
                const auto Bytes = readWork( Repo.Info().workTree_ + '/' + QString::fromUtf8( Asked.path_ ), Side.size_, Side.exists_, Context );
                if( !Bytes.HasValue() ) return fail( Bytes.Failure() );
                if( Side.exists_ ) Found = Side.size_ > DiffLimit ? large( DisplayPath( Asked.path_ ) ) : fill( Side, Bytes.Value(), DisplayPath( Asked.path_ ), RawPointer, Context.stopToken_ );
            } else {
                const auto Entry = Repo.Entry( Asked.commit_, Asked.path_, Context );
                if( !Entry.HasValue() ) {
                    if( Entry.Failure().code_ == code::PathMissing ) continue;
                    return fail( Entry.Failure() );
                }
                Side.exists_ = true; Side.size_ = Entry.Value().size_;
                if( Entry.Value().kind_ == TreeKind::Submodule || Entry.Value().kind_ == TreeKind::Folder ) Found = Obstacle::Submodule;
                else {
                    // 크기를 먼저 묻고, 한도를 넘으면 내용은 요청하지 않는다. 수백 MiB 를 풀고 나서 크다고 말하면 늦다.
                    const auto Head = Repo.ReadBlobHead( Entry.Value().id_, DiffLimit, Context );
                    if( !Head.HasValue() ) {
                        if( Head.Failure().code_ != code::ObjectMissing ) return fail( Head.Failure() );
                        Found = Obstacle::NotReceived;
                    } else {
                        Side.size_ = Head.Value().size_;
                        Found = Head.Value().truncated_ ? large( DisplayPath( Asked.path_ ) ) : fill( Side, Head.Value().bytes_, DisplayPath( Asked.path_ ), RawPointer, Context.stopToken_ );
                    }
                }
            }
            Value->obstacles_[ size_t( At ) ] = Found;
        }
        // 두 쪽의 이유가 다르면 사용자가 할 일이 있는 것부터 알린다. 다른 쪽의 이유도 화면이 함께 적는다.
        for( const auto Which : { Obstacle::NotReceived, Obstacle::Submodule, Obstacle::Lfs, Obstacle::TooLarge, Obstacle::TooManyLines, Obstacle::Image, Obstacle::Binary } ) {
            if( !Value->Blocked( Which ) ) continue;
            Value->obstacle_ = Which; Value->obstacleSide_ = Value->obstacles_[ 1 ] == Which ? 1 : 0;
            break;
        }
        if( Context.stopToken_.stop_requested() ) return fail( failure( "canceled", storage::ErrorCategory::Cancelled ) );
        if( Value->obstacle_ != Obstacle::None ) return Value;
        if( !Value->sides_[ 0 ].exists_ && !Value->sides_[ 1 ].exists_ ) return fail( failure( code::PathMissing, storage::ErrorCategory::NotFound ) );
        if( !Value->Both() ) return Value;

        std::atomic_bool Canceled = false;
        const std::stop_callback Watch( Context.stopToken_, [&Canceled] { Canceled = true; } );
        hc::compare::Budget Limits; Limits.canceled_ = &Canceled; Limits.rangesOnly_ = true;
        const auto& Old = Value->sides_[ 0 ].text_; const auto& New = Value->sides_[ 1 ].text_;
        try {
            Value->edits_ = hc::compare::Diff( Old, New, Limits );
            Value->alignment_ = hc::compare::AlignmentMap::Build( size_t( Value->sides_[ 0 ].Lines() ), size_t( Value->sides_[ 1 ].Lines() ), Value->edits_, Limits ).WithSimilarLines( Old, New, Limits );
            Value->inline_ = hc::compare::BuildInlineDiff( Old, New, Value->edits_, Limits, &Value->alignment_ );
            widen( *Value, Context.stopToken_ );
            for( const auto& Run : Value->alignment_.Runs() ) {
                if( Run.changed_ || Value->breaksDiffer_ ) continue;
                for( size_t At = 0; At < Run.end_[ 0 ] - Run.begin_[ 0 ] && !Value->breaksDiffer_; ++At ) Value->breaksDiffer_ = Value->sides_[ 0 ].breaks_[ Run.begin_[ 0 ] + At ] != Value->sides_[ 1 ].breaks_[ Run.begin_[ 1 ] + At ];
            }
        }
        catch( const std::exception& Reason ) {
            if( Canceled ) return fail( failure( "canceled", storage::ErrorCategory::Cancelled ) );
            // 시간 · 작업량 · 메모리 한도를 넘은 비교다. 두 내용은 있으므로 전체가 바뀐 것으로 보이지 않게 이유를 보인다.
            qCWarning( gitDiffLog ) << "diff stopped" << Reason.what();
            Value->obstacle_ = Obstacle::TooSlow;
        }
        return Value;
    }

    std::shared_ptr<const DiffRows> DiffContent::Rows( const DiffView::Mode Mode, const std::stop_token& Stop ) const
    try {
        const auto Held = std::make_shared<DiffRows>();
        auto& Result = *Held; Result.mode_ = Mode;
        using Kind = DiffRow::Kind;
        // 한 구간이 파일 전체일 수도 있으므로 구간이 아니라 줄마다 센다.
        const auto add = [&]( const DiffRow& Row ) { checkStop( Stop, Result.rows_.size() ); Result.rows_.push_back( Row ); };
        // 차이의 끝도 여기서 찾는다. 그릴 때마다 구간을 훑지 않는다.
        const auto finish = [&] {
            for( size_t At = 0; At < Result.changes_.size(); ++At ) {
                const size_t Next = At + 1 < Result.changes_.size() ? size_t( Result.changes_[ At + 1 ] ) : Result.rows_.size();
                size_t To = size_t( Result.changes_[ At ] );
                for( ; To < Next && Result.rows_[ To ].kind_ != Kind::Same && Result.rows_[ To ].kind_ != Kind::Hunk; ++To ) checkStop( Stop, To );
                Result.ends_.push_back( int( To ) );
            }
            return Held;
        };
        const int Single = sides_[ 1 ].exists_ ? 1 : 0;
        if( Mode == DiffView::Mode::Content || ( !Both() && Mode == DiffView::Mode::SideBySide ) ) {
            const auto& Side = sides_[ size_t( Single ) ];
            for( int At = 0; At < Side.Lines(); ++At ) add( { Single ? -1 : At, Single ? At : -1, Mode == DiffView::Mode::Content ? Kind::Same : Single ? Kind::Added : Kind::Removed } );
            if( Mode != DiffView::Mode::Content && !Result.rows_.empty() ) Result.changes_.push_back( 0 );
            return finish();
        }
        std::vector<int> Gone, Come;
        if( Mode == DiffView::Mode::SideBySide ) {
            bool Before = false;
            for( const auto& Run : alignment_.Runs() ) {
                if( Run.changed_ && !Before ) Result.changes_.push_back( int( Result.rows_.size() ) );
                Before = Run.changed_;
                if( Run.changed_ ) pairs( Run, apart_, Gone, Come, [&]( const int Old, const int New ) { add( { Old, New, New < 0 ? Kind::Removed : Old < 0 ? Kind::Added : Kind::Changed } ); } );
                else for( auto Old = int( Run.begin_[ 0 ] ), New = int( Run.begin_[ 1 ] ); Old < int( Run.end_[ 0 ] ); ) add( { Old++, New++, Kind::Same } );
            }
            return finish();
        }
        // 위아래: 바뀐 곳과 앞뒤 세 줄. 사이가 가까우면 한 구역으로 잇는다.
        constexpr int Around = 3;
        std::vector<hc::compare::Edit> Whole;
        if( !Both() ) Whole.push_back( { 0, size_t( sides_[ 0 ].Lines() ), 0, size_t( sides_[ 1 ].Lines() ), {} } );
        const auto& Edits = Both() ? edits_ : Whole;
        const auto& Runs = alignment_.Runs(); size_t Run = 0;
        Scopes Outer( sides_[ size_t( Single ) ] );
        for( size_t First = 0; First < Edits.size(); ) {
            size_t Last = First;
            while( Last + 1 < Edits.size() && Edits[ Last + 1 ].begin_ <= Edits[ Last ].end_ + 2 * Around ) ++Last;
            const int Lead = int( qMin<size_t>( Around, qMin( Edits[ First ].begin_, Edits[ First ].otherBegin_ ) ) );
            int Old = int( Edits[ First ].begin_ ) - Lead, New = int( Edits[ First ].otherBegin_ ) - Lead;
            auto Title = DiffView::tr( "@@ %1줄부터" ).arg( ( Single ? New : Old ) + 1 );
            const int Changed = Single ? int( Edits[ First ].otherBegin_ ) : int( Edits[ First ].begin_ );
            if( const auto Scope = Outer.At( qMin( Changed, sides_[ size_t( Single ) ].Lines() ) - 1 ); !Scope.isEmpty() ) Title += QStringLiteral( " · " ) + Scope;
            Result.hunks_.insert( int( Result.rows_.size() ), Title );
            add( { -1, -1, Kind::Hunk } );
            for( size_t At = First; At <= Last; ++At ) {
                const auto& Edit = Edits[ At ];
                while( Old < int( Edit.begin_ ) ) add( { Old++, New++, Kind::Same } );
                Result.changes_.push_back( int( Result.rows_.size() ) );
                const auto put = [&]( const int Gone, const int Come ) {
                    if( Gone >= 0 ) { add( { Gone, -1, Kind::Removed } ); Old = Gone + 1; }
                    if( Come >= 0 ) { add( { -1, Come, Kind::Added } ); New = Come + 1; }
                };
                // 고친 줄은 지운 줄 바로 아래에 넣은 줄을 둔다. 나란히 보기와 같은 짝을 쓴다.
                while( Run < Runs.size() && Runs[ Run ].end_[ 0 ] <= Edit.begin_ && Runs[ Run ].end_[ 1 ] <= Edit.otherBegin_ ) ++Run;
                for( ; Run < Runs.size() && Runs[ Run ].end_[ 0 ] <= Edit.end_ && Runs[ Run ].end_[ 1 ] <= Edit.otherEnd_; ++Run ) if( Runs[ Run ].changed_ ) pairs( Runs[ Run ], apart_, Gone, Come, put );
                // 짝을 찾지 않은 한쪽뿐인 파일
                while( Old < int( Edit.end_ ) ) add( { Old++, -1, Kind::Removed } );
                while( New < int( Edit.otherEnd_ ) ) add( { -1, New++, Kind::Added } );
            }
            for( int Tail = 0; Tail < Around && Old < sides_[ 0 ].Lines() && New < sides_[ 1 ].Lines(); ++Tail ) add( { Old++, New++, Kind::Same } );
            First = Last + 1;
        }
        return finish();
    }
    catch( const Stopped& ) { return {}; }
}
