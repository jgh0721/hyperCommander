#include "stdafx.h"
#include "media.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "networkZip.hpp"
#include "UniqueLibs/comic/comicName.hpp"
#include "UniqueLibs/comic/comicPages.hpp"
#include "UniqueLibs/document/imageZipRecovery.hpp"
#include "HyperEditor/src/pdf/PDFRenderSession.h"
/// 공통 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"
/// 외부 라이브러리
#include <fpdf_doc.h>
/// 선언 헤더파일들
#include <cmath>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <QUrl>
#include <QRegularExpression>

namespace hc::books::detail
{
    namespace
    {
        QByteArray Contents( const QString& Path, Stop Token )
        {
            QFile File( Path );
            Require( File.open( QIODevice::ReadOnly ), "book-busy" );
            constexpr qsizetype Limit = 512 * 1024 * 1024;
            Require( File.size() <= Limit, "book-size-limit" );
            QByteArray Bytes;
            while( !File.atEnd() )
            {
                Check( Token );
                const auto Part = File.read( 1024 * 1024 );
                Require( !Part.isEmpty(), "book-busy" );
                Bytes += Part;
                Require( Bytes.size() <= Limit, "book-size-limit" );
            }
            return Bytes;
        }
        QImage Pdf( Volume& V, QSize Bound, Stop Token )
        {
            QFile File( V.path_ );
            Require( File.open( QIODevice::ReadOnly ), "book-busy" );
            Require( File.size() >= 0 && File.size() <= ( std::numeric_limits<unsigned long>::max )(),
                     "book-size-limit" );
            struct Reader
            {
                QFile& file_;
                Stop stop_;
            } Source{ File, Token };
            FPDF_FILEACCESS Access{};
            Access.m_FileLen = static_cast<unsigned long>( File.size() );
            Access.m_Param = &Source;
            Access.m_GetBlock = []( void* Context, unsigned long Offset, unsigned char* Data,
                                    unsigned long Count ) -> int {
                auto& Input = *static_cast<Reader*>( Context );
                return !Input.stop_.stop_requested() && Input.file_.seek( Offset ) &&
                       Input.file_.read( reinterpret_cast<char*>( Data ), Count ) == Count;
            };
            PdfiumLock Hold;
            Check( Token );
            auto Doc = FPDF_LoadCustomDocument( &Access, nullptr );
            if( !Doc )
                throw QString( FPDF_GetLastError() == FPDF_ERR_PASSWORD ? "pdf-password" : "pdf-format" );
            auto Close = qScopeGuard( [&] { FPDF_CloseDocument( Doc ); } );
            auto Text = [&]( const char* Tag ) {
                auto Size = FPDF_GetMetaText( Doc, Tag, nullptr, 0 );
                if( Size <= 2 || Size > 1024 * 1024 )
                    return QString{};
                QByteArray Data( Size, '\0' );
                if( FPDF_GetMetaText( Doc, Tag, Data.data(), Size ) != Size )
                    return QString{};
                return QString::fromUtf16( reinterpret_cast<const char16_t*>( Data.constData() ), Size / 2 - 1 )
                    .trimmed();
            };
            V.reading_.position_.pageCount_ = FPDF_GetPageCount( Doc );
            Require( V.reading_.position_.pageCount_ > 0, "pdf-pages" );
            auto& M = V.metadata_;
            M.title_ = Text( "Title" );
            M.author_ = Text( "Author" );
            M.summary_ = Text( "Subject" );
            auto Date = Text( "CreationDate" );
            M.year_ = Date.mid( Date.startsWith( "D:" ) ? 2 : 0, 4 ).toInt();
            V.hasMetadata_ = !M.title_.isEmpty() || !M.author_.isEmpty() || M.year_ || !M.summary_.isEmpty();
            if( Bound.isEmpty() )
                return {};
            auto Page = FPDF_LoadPage( Doc, 0 );
            Require( Page, "pdf-page" );
            auto Finish = qScopeGuard( [&] { FPDF_ClosePage( Page ); } );
            const QSizeF Points( FPDF_GetPageWidthF( Page ), FPDF_GetPageHeightF( Page ) );
            Require( !Points.isEmpty() && std::isfinite( Points.width() ) && std::isfinite( Points.height() ),
                     "pdf-size" );
            auto Size = Points.scaled( Bound, Qt::KeepAspectRatio ).toSize().expandedTo( { 1, 1 } ).boundedTo( Bound );
            QImage Image( Size, QImage::Format_RGB32 );
            Require( !Image.isNull(), "pdf-image" );
            Image.fill( Qt::white );
            auto Bitmap = FPDFBitmap_CreateEx( Image.width(), Image.height(), FPDFBitmap_BGRx, Image.bits(),
                                               int( Image.bytesPerLine() ) );
            Require( Bitmap, "pdf-bitmap" );
            auto Release = qScopeGuard( [&] { FPDFBitmap_Destroy( Bitmap ); } );
            FPDF_RenderPageBitmap( Bitmap, Page, 0, 0, Image.width(), Image.height(), 0, FPDF_ANNOT );
            return Image;
        }
        QImage Epub( Volume& V, QSize Bound, Stop Token )
        {
            using namespace document::epub::detail;
            try
            {
                QFile Package( V.path_ );
                Require( Package.open( QIODevice::ReadOnly ), "book-busy" );
                Require( Package.size() > 0 && Package.size() <= 512 * 1024 * 1024, "book-size-limit" );
                // Archive는 중앙 목록과 선택한 항목만 참조한다. 파일 전체를 복사하지 않는다.
                // 원격 파일을 매핑하면 연결 단절 때 메모리 접근 자체가 실패할 수 있다.
                auto* Data = Remote( V.path_ ) ? nullptr : Package.map( 0, Package.size() );
                const auto Bytes =
                    Data ? QByteArray::fromRawData( reinterpret_cast<const char*>( Data ), Package.size() )
                         : Contents( V.path_, Token );
                Archive Book( Bytes, [Token] { return Token.stop_requested(); } );
                QXmlStreamReader Container( Book.Read( "META-INF/container.xml" ) );
                QString Opf;
                while( !Container.atEnd() )
                {
                    Container.readNext();
                    if( Container.isStartElement() && Container.name() == u"rootfile" )
                    {
                        Opf = Canonical( Container.attributes().value( "full-path" ).toString() );
                        break;
                    }
                }
                Require( !Opf.isEmpty() && Book.Contains( Opf ), "epub-container" );
                QXmlStreamReader Xml( Book.Read( Opf ) );
                QString CoverId, CoverHref, Series, Number, Collection;
                QHash<QString, QString> Hrefs, Positions;
                auto& M = V.metadata_;
                bool Meta = false;
                while( !Xml.atEnd() )
                {
                    Check( Token );
                    Xml.readNext();
                    if( Xml.isEndElement() && Xml.name() == u"metadata" )
                        Meta = false;
                    if( !Xml.isStartElement() )
                        continue;
                    auto Name = Xml.name().toString();
                    auto A = Xml.attributes();
                    if( Name == "metadata" )
                    {
                        Meta = true;
                        continue;
                    }
                    if( Name == "item" )
                    {
                        const auto Href = A.value( "href" ).toString();
                        Hrefs.insert( A.value( "id" ).toString(), Href );
                        if( A.value( "properties" ).toString().simplified().split( ' ' ).contains( "cover-image" ) )
                            CoverHref = Href;
                        continue;
                    }
                    if( !Meta )
                        continue;
                    const auto Text = Xml.readElementText( QXmlStreamReader::IncludeChildElements ).trimmed();
                    if( Name == "title" && M.title_.isEmpty() )
                        M.title_ = Text;
                    else if( Name == "creator" && !Text.isEmpty() )
                        M.author_ += ( M.author_.isEmpty() ? "" : ", " ) + Text;
                    else if( Name == "publisher" )
                        M.publisher_ = Text;
                    else if( Name == "description" )
                        M.summary_ = Text;
                    else if( Name == "date" )
                        M.year_ = Text.left( 4 ).toInt();
                    else if( Name == "subject" && !Text.isEmpty() )
                        M.genres_ << Text;
                    else if( Name == "meta" )
                    {
                        auto Property = A.value( "property" ), Tag = A.value( "name" );
                        const auto Content = A.value( "content" ).toString();
                        if( Tag == u"cover" )
                            CoverId = Content;
                        if( Tag == u"calibre:series" )
                            Series = Content;
                        if( Tag == u"calibre:series_index" )
                            Number = Content;
                        if( Property == u"belongs-to-collection" && M.series_.isEmpty() )
                        {
                            M.series_ = Text;
                            Collection = A.value( "id" ).toString();
                        }
                        if( Property == u"group-position" )
                            Positions.insert( A.value( "refines" ).toString().remove( '#' ), Text );
                    }
                }
                Require( !Xml.hasError(), "epub-opf" );
                if( M.series_.isEmpty() )
                    M.series_ = Series;
                M.number_ = Positions.value( Collection, Number );
                V.hasMetadata_ =
                    !M.title_.isEmpty() || !M.author_.isEmpty() || !M.series_.isEmpty() || !M.genres_.isEmpty();
                if( !M.number_.isEmpty() )
                    V.numberSource_ = "OPF";
                if( Bound.isEmpty() )
                    return {};
                if( CoverHref.isEmpty() )
                    CoverHref = Hrefs.value( CoverId );
                const auto Href = QUrl::fromPercentEncoding( CoverHref.toUtf8() );
                Require( !Href.isEmpty() && !Href.startsWith( '/' ) && !Href.contains( ':' ) && !Href.contains( '\\' ),
                         "epub-cover" );
                const auto Target = Canonical( QDir::cleanPath( Opf.left( Opf.lastIndexOf( '/' ) + 1 ) + Href ) );
                return comic::DecodePage( Book.Read( Target ), Bound );
            }
            catch( const document::epub::detail::Rejected& Failure )
            {
                throw Failure.code_;
            }
        }
        void Fields( Volume& V, const comic::ComicInfo& Info )
        {
            using F = comic::Field;
            auto& M = V.metadata_;
            V.hasMetadata_ = !Info.IsEmpty();
            M.title_ = Info.Value( F::Title );
            M.series_ = Info.Value( F::Series );
            M.number_ = Info.Value( F::Number );
            M.author_ = Info.Value( F::Writer );
            if( M.author_.isEmpty() )
                M.author_ = Info.Value( F::Penciller );
            M.summary_ = Info.Value( F::Summary );
            M.publisher_ = Info.Value( F::Publisher );
            M.year_ = Info.Integer( F::Year ).value_or( 0 );
            M.genres_ = Info.ListOf( F::Genre ) + Info.ListOf( F::Tags );
            M.genres_.removeDuplicates();
            auto Manga = Info.Value( F::Manga );
            if( Manga == "YesAndRightToLeft" )
                M.direction_ = Direction::RightToLeft;
            if( Manga == "No" )
                M.direction_ = Direction::LeftToRight;
            if( !M.number_.isEmpty() )
                V.numberSource_ = "ComicInfo.xml";
        }
        void Recover( Volume& V, storage::OperationContext Context )
        {
            auto Found = document::zipRecovery::Scan( V.path_, Context );
            if( !Found.HasValue() )
                return;
            int Images = 0;
            for( const auto& Item : Found.Value() )
            {
                if( !Item.name_.compare( "ComicInfo.xml", Qt::CaseInsensitive ) && Item.size_ < 32ULL * 1024 * 1024 )
                {
                    auto Xml = document::zipRecovery::Read( V.path_, Item, Context );
                    if( Xml.HasValue() && Xml.Value().warning_.isEmpty() )
                        if( auto Info = comic::ComicInfo::Parse( Xml.Value().bytes_ ) )
                        {
                            Fields( V, *Info );
                            V.reading_.position_.pageCount_ = Info->Integer( comic::Field::PageCount ).value_or( 0 );
                        }
                }
                if( !ImageName( Item.name_ ) )
                    continue;
                if( Images++ != V.readablePages_ )
                    continue;
                auto Content = document::zipRecovery::Read( V.path_, Item, Context );
                if( Content.HasValue() && Content.Value().warning_.isEmpty() &&
                    !comic::DecodePage( Content.Value().bytes_, { 64, 64 } ).isNull() )
                    ++V.readablePages_;
            }
            if( Images )
                V.error_ = "image-recovery-partial-directory";
        }
        void Failure( Volume& V, const storage::Error& E )
        {
            using C = storage::ErrorCategory;
            V.error_ = QString::fromStdString( E.code_ );
            if( V.error_.contains( "password" ) || V.error_ == "7zip-extract-result:9" )
                V.availability_ = Availability::Locked;
            else if( E.category_ == C::NotFound )
                V.availability_ = Availability::Missing;
            else if( E.retryable_ || E.category_ == C::StaleRevision || E.category_ == C::AccessDenied ||
                     V.error_ == "deadline-exceeded" || V.error_.contains( "host-" ) )
                V.availability_ = Availability::Busy;
            else
                V.availability_ = Availability::Damaged;
        }
        // 첫 쪽 검증과 웹툰 판별에 필요한 항목만 한 세션에서 읽는다.
        // 묶음 판독이 실패하면 기존 순서로 다시 읽어 손상 지점과 오류를 구분한다.
        bool ReadSamples( const comic::Book& Book, const QList<qsizetype>& Samples, const Backend& Reader,
                          const storage::OperationContext& Context, QList<QSize>& Sizes )
        {
            if( Book.kind_ == comic::BookKind::Folder )
                return false;
            QStringList Names;
            for( auto At : Samples )
            {
                const auto& Page = Book.images_.at( At );
                if( Page.size_ < 0 || Page.size_ > comic::MaxPageBytes || Names.contains( Page.name_ ) )
                    return false;
                Names << Page.name_;
            }
            bool FirstOk = false;
            QList<QSize> Measured;
            const auto Read = comic::VisitBookEntries(
                Book.path_, Names, comic::MaxPageBytes,
                [&]( qsizetype At, const QByteArray& Bytes ) {
                    if( At == 0 )
                        FirstOk = !comic::DecodePage( Bytes, { 64, 64 } ).isNull();
                    else
                        Measured << comic::PageSizeOf( Bytes );
                },
                Context, Reader );
            if( !Read.HasValue() || !FirstOk || Measured.size() + 1 != Names.size() )
                return false;
            Sizes = std::move( Measured );
            return true;
        }
        bool Comic( Entry& Item, Stop Token, Backend& Reader, const Hook& Options, ZipSample* Preview )
        {
            auto Context = storage::OperationContext::WithStallLimit( Token, std::chrono::seconds( 20 ) );
            auto& V = Item.volume_;
            if( !Preview && !Item.directory_ && !Reader )
            {
                if( Options && Options->backend_ )
                    Options->backend_();
                Reader = comic::MakeBookBackend();
            }
            auto Backend = Item.directory_ ? nullptr : Reader;
            auto Read = Preview ? storage::Result<comic::Book>( std::move( Preview->book_ ) )
                                : comic::ReadBook( V.path_, Context, Backend );
            if( !Read.HasValue() )
            {
                Check( Token );
                Failure( V, Read.Failure() );
                auto Ext = QFileInfo( V.path_ ).suffix().toLower();
                if( V.availability_ == Availability::Damaged && ( Ext == "zip" || Ext == "cbz" || Ext == "zipx" ) )
                    Recover( V, Context );
                return V.error_ != "comic-book-format" || Ext.startsWith( "cb" );
            }
            auto& Book = Read.Value();
            if( Book.images_.isEmpty() )
                return false;
            V.reading_.position_.pageCount_ = int( Book.images_.size() );
            for( const auto& Page : std::as_const( Book.images_ ) )
                Item.pages_ << Page.name_;
            if( Book.info_ )
                Fields( V, *Book.info_ );
            if( Book.encrypted_ )
                throw QString( "archive-password-required" );
            // IsStrip과 같은 표본을 한 번만 풀어 화 단위 여부까지 판단한다.
            const auto Count = Book.images_.size();
            bool Validated = Preview != nullptr;
            if( Count >= 2 )
            {
                const auto Samples = SamplePages( Count );
                QList<QSize> Sizes;
                if( Preview )
                    Sizes = std::move( Preview->sizes_ );
                else
                    Validated = ReadSamples( Book, Samples, Backend, Context, Sizes );
                if( !Validated )
                {
                    Check( Token );
                    for( auto At : std::as_const( Samples ) )
                    {
                        if( !At )
                            continue;
                        auto Bytes = comic::ReadBookEntry( Book.path_, Book.images_[At].name_, comic::MaxPageBytes,
                                                           Context, Backend );
                        if( !Bytes.HasValue() )
                        {
                            Failure( V, Bytes.Failure() );
                            break;
                        }
                        Sizes << comic::PageSizeOf( Bytes.Value() );
                    }
                }
                QList<double> Ratios;
                for( const auto& Size : std::as_const( Sizes ) )
                    if( !Size.isEmpty() )
                        Ratios << double( Size.height() ) / Size.width();
                if( comic::LooksLikeStrip( Sizes ) && !Ratios.isEmpty() )
                {
                    V.kind_ = Kind::Webtoon;
                    std::ranges::sort( Ratios );
                    auto Median = ( Ratios.at( ( Ratios.size() - 1 ) / 2 ) + Ratios.at( Ratios.size() / 2 ) ) / 2;
                    const QRegularExpression Episode(
                        QStringLiteral( R"((?:\d+\s*화|(?:^|[\W_])ep(?:isode)?[._ -]*\d+))" ),
                        QRegularExpression::CaseInsensitiveOption );
                    V.episodic_ = Median >= 5 || std::ranges::any_of( Item.pages_, [&]( const QString& P ) {
                                      return Episode.match( QFileInfo( P ).fileName() ).hasMatch();
                                  } );
                }
            }
            // 일부만 읽힌 권은 앞에서 실제로 그릴 수 있었던 쪽까지만 안내한다.
            if( !Validated && V.availability_ == Availability::Ready )
            {
                const int Sample =
                    Book.kind_ == comic::BookKind::Folder && Book.images_.size() <= 3 ? int( Book.images_.size() ) : 1;
                for( int I = 0; I < Sample; ++I )
                {
                    auto Page = comic::ReadPage( V.path_, Book.images_.at( I ).name_, { 64, 64 }, Context, Backend );
                    if( !Page.HasValue() )
                    {
                        Failure( V, Page.Failure() );
                        if( V.availability_ == Availability::Damaged )
                            V.readablePages_ = I;
                        return true;
                    }
                }
            }
            if( V.availability_ == Availability::Damaged )
            {
                for( const auto& Page : Book.images_ )
                {
                    Check( Token );
                    if( !comic::ReadPage( V.path_, Page.name_, { 64, 64 }, Context, Backend ).HasValue() )
                        break;
                    ++V.readablePages_;
                }
            }
            return true;
        }
    }
    void InitPdf()
    {
        static const bool Started = [] {
            PdfiumLock Hold;
            FPDF_InitLibrary();
            return true;
        }();
        Q_UNUSED( Started );
    }
    QString Group( const Volume& V )
    {
        const auto& M = V.metadata_;
        if( M.series_.isEmpty() )
            return "volume:" + ( V.id_.isEmpty() ? Key( V.path_ ) : V.id_ );
        const auto Author = comic::ComparableTitle( M.author_ );
        const auto Name = comic::ComparableTitle( M.series_ );
        return QString::number( int( V.kind_ ) ) + "|" + ( Name.isEmpty() ? M.series_ : Name ) + "|" + Author + "|" +
               ( Author.isEmpty() ? Key( QFileInfo( V.path_ ).path() ) : QString{} );
    }
    bool Inspect( Entry& Item, const QStringList& Siblings, Stop Token, Backend& Reader, const Hook& Options,
                  ZipSample* Sample )
    {
        auto& V = Item.volume_;
        QFileInfo Info( V.path_ );
        const auto Ext = Item.directory_ ? QString{} : Info.suffix().toLower();
        V.kind_ = Ext == "epub" ? Kind::Epub : Ext == "pdf" ? Kind::Pdf : Kind::Comic;
        V.availability_ = Availability::Ready;
        try
        {
            if( Item.deferred_ )
            {
                V.availability_ = Availability::Pending;
                V.error_ = "cloud-placeholder";
            }
            else if( Item.fingerprint_.isEmpty() )
                throw QString( "book-busy" );
            else if( V.kind_ == Kind::Epub )
                Epub( V, {}, Token );
            else if( V.kind_ == Kind::Pdf )
                Pdf( V, {}, Token );
            else if( !Comic( Item, Token, Reader, Options, Sample ) )
                return false;
        }
        catch( const QString& E )
        {
            Check( Token );
            V.error_ = E;
            V.availability_ = E.contains( "password" ) || E.contains( "encrypted" ) ? Availability::Locked
                              : E == "book-busy" || E == "book-size-limit"          ? Availability::Busy
                                                                                    : Availability::Damaged;
        }
        Check( Token );
        auto& M = V.metadata_;
        const auto Name = Item.directory_ ? Info.fileName() : Info.completeBaseName();
        const auto Parsed =
            comic::ParseComicName( Name, { Info.dir().dirName() }, Siblings.mid( 0, 32 ), Item.directory_ );
        if( M.author_.isEmpty() )
            M.author_ = Parsed.authors_.join( ", " );
        if( M.publisher_.isEmpty() )
            M.publisher_ = Parsed.publisher_;
        if( M.number_.isEmpty() )
        {
            M.number_ = Parsed.number_;
            if( M.number_.isEmpty() && Parsed.volume_ )
                M.number_ = QString::number( *Parsed.volume_ );
            if( M.number_.isEmpty() && ( Parsed.special_ || Name.contains( "번외" ) ) )
                M.number_ = "번외";
            if( !M.number_.isEmpty() )
                V.numberSource_ = "파일 이름";
        }
        if( M.series_.isEmpty() && !M.number_.isEmpty() )
            M.series_ = Parsed.title_;
        if( M.title_.isEmpty() )
            M.title_ = M.series_.isEmpty() ? Name : M.series_;
        return true;
    }
    QImage ReadCover( const Volume& Source, QSize Bound, Stop Token )
    {
        Volume V = Source;
        if( V.kind_ == Kind::Pdf )
            return Pdf( V, Bound, Token );
        if( V.kind_ == Kind::Epub )
            return Epub( V, Bound, Token );
        auto Context = storage::OperationContext::WithStallLimit( Token, std::chrono::seconds( 20 ) );
        auto Backend = QFileInfo( V.path_ ).isDir() ? nullptr : comic::MakeBookBackend();
        auto Book = comic::ReadBook( V.path_, Context, Backend );
        Require( Book.HasValue() && !Book.Value().images_.isEmpty(), "comic-cover" );
        auto Image = comic::ReadPage( V.path_, Book.Value().images_.front().name_, Bound, Context, Backend );
        Require( Image.HasValue(), "comic-cover" );
        return Image.Value();
    }
}
