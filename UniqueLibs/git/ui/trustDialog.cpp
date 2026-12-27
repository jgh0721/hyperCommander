#include "stdafx.h"
#include "trustDialog.hpp"

/// 모듈
#include "gitErrorText.hpp"
#include "gitParts.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtDialogFrame.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
using fm::ui::Button;

QString setup::WrapPath( QString Text )
{
    // QLabel은 공백이 없는 긴 경로를 한 낱말로 본다. 화면 표시용 사본에만 줄바꿈 기회를 준다.
    static const QRegularExpression Break( QStringLiteral( R"((\\|[^\s\\]{24}(?=[^\s\\])))" ) );
    return Text.replace( Break, QStringLiteral( "\\1\u200b" ) );
}

QString setup::TrustSubtitle( const Candidate& Info )
{
    return QObject::tr( "%1 · 만든 사용자: %2" ).arg( QDir::toNativeSeparators( Info.bare_ ? Info.gitDirectory_ : Info.workTree_ ),
                                                     Info.ownerName_.isEmpty() ? QObject::tr( "알 수 없음" ) : Info.ownerName_ );
}

namespace
{
    // DialogHeader의 기본 그림 목록에 없는 연결 고리는 Git 이력의 LFS 그림을 같은 배지에 넣는다.
    class ChainBadge final : public QWidget
    {
        void paintEvent( QPaintEvent* ) override
        {
            const auto& Colors = fm::style::themeColorsFor( this );
            QPainter Painter( this );
            fm::style::paintBadge( &Painter, rect(), fm::style::Tone::Info, Colors );
            PaintPicture( &Painter, Picture::Chain, QRectF( width() / 4, height() / 4, width() / 2, height() / 2 ),
                          fm::style::badgeColors( fm::style::Tone::Info, Colors ).icon );
        }
    };

    void lfsHeader( QDialog* Dialog, const QString& Subtitle )
    {
        auto* Group = new QWidget( Dialog );
        auto* Line = new QHBoxLayout( Group );
        Line->setContentsMargins( 0, 0, 0, 0 );
        auto* Badge = new ChainBadge;
        Line->addWidget( Badge, 0, Qt::AlignTop );
        auto* Header = new fm::ui::DialogHeader;
        Header->setObjectName( "hc.dialog.header" );
        Header->setTitle( Dialog->windowTitle() );
        Header->setSubtitle( Subtitle );
        Header->setSubtitleWrap( true );
        Line->addWidget( Header, 1 );
        hc::ui::ApplyFrameMetrics( Group, [Group, Badge, Line] {
            const bool Paper = fm::style::themeColorsFor( Group ).isPaperFluent();
            Line->setSpacing( Paper ? 16 : 14 );
            Badge->setFixedSize( Paper ? QSize( 32, 32 ) : QSize( 40, 40 ) );
            Badge->update();
        } );
        hc::ui::PlaceHeaderBand( Dialog, Group, true, false );
    }
}

bool setup::Ask( QWidget* Parent, const QString& Title, const QString& Subtitle, const QString& Message,
                 const QString& Reject, const QString& Accept, Prompt Kind, const QString& Details )
{
    QDialog Dialog( Parent );
    Dialog.setWindowTitle( Title );
    auto* Content = new QVBoxLayout( &Dialog );
    Content->setSpacing( 16 );
    const auto Add = [&]( const QString& Text, bool Secondary = false ) {
        auto* Line = new fm::ui::Label( &Dialog );
        if( Secondary ) Line->setTone( fm::ui::Label::Secondary );
        Line->setTextFormat( Qt::PlainText );
        Line->setWordWrap( true );
        Line->setText( Text );
        Content->addWidget( Line );
        return Line;
    };
    const auto Paragraphs = Message.split( "\n\n" );
    for( int I = 0; I < Paragraphs.size(); ++I ) Add( Paragraphs[I], I > 0 );
    auto* More = Add( WrapPath( Details ) );
    More->hide();
    hc::ui::DialogFrameOptions Options;
    Options.subtitle_ = Subtitle;
    Options.header_ = Kind != Prompt::Lfs;
    Options.glyph_ = Kind == Prompt::Trust ? fm::ui::glyph::Lock : fm::ui::glyph::Info;
    Options.minimize_ = false;
    // LFS 머리띠는 뒤에서 붙이므로 공용 틀이 테두리를 고르기 전에 표시줄 방식을 맞춘다.
    if( Kind == Prompt::Lfs ) Dialog.setWindowFlag( Qt::FramelessWindowHint );
    auto* Row = hc::ui::ApplyDialogFrame( &Dialog, Options );
    if( Kind == Prompt::Lfs ) lfsHeader( &Dialog, Subtitle );
    for( int I = 0; I < Content->count(); ++I ) UseBodyFont( Content->itemAt( I )->widget() );
    if( !Details.isEmpty() )
    {
        auto* Toggle = new Button( QObject::tr( "자세히(&D)" ) );
        Toggle->setRole( Button::Link );
        MakeSmall( Toggle );
        Toggle->setGlyph( fm::ui::glyph::ChevronRight );
        Toggle->setCheckable( true );
        Toggle->setAutoDefault( false );
        Row->insertWidget( 0, Toggle );
        QObject::connect( Toggle, &QAbstractButton::toggled, &Dialog, [&, Toggle, More]( bool Checked ) {
            Toggle->setGlyph( Checked ? fm::ui::glyph::ChevronDown : fm::ui::glyph::ChevronRight );
            More->setVisible( Checked );
            Dialog.resize( Dialog.width(), Dialog.heightForWidth( Dialog.width() ) );
        } );
    }
    auto* No = new Button( Reject );
    auto* Yes = new Button( Accept );
    Row->addWidget( No );
    Row->addWidget( Yes );
    QObject::connect( No, &QPushButton::clicked, &Dialog, &QDialog::reject );
    QObject::connect( Yes, &QPushButton::clicked, &Dialog, &QDialog::accept );
    auto* Primary = Kind == Prompt::Lfs ? Yes : No;
    Primary->setRole( Button::Primary );
    Primary->setDefault( true );
    Primary->setFocus();
    Dialog.resize( 660, Dialog.heightForWidth( 660 ) );
    return Dialog.exec() == QDialog::Accepted;
}

void setup::ShowTrustFailure( QWidget* Parent, bool Removing )
{
    const auto Reason = Removing ? QObject::tr( "저장소를 신뢰 목록에서 빼지 못했습니다. 이 저장소가 여전히 신뢰 목록에 있을 수 있습니다." )
                                 : QObject::tr( "저장소를 신뢰 목록에 추가하지 못했습니다." );
    hc::ui::MessageDialog::warning( Parent, QObject::tr( "신뢰 목록 저장 실패" ),
        Reason + "\n" + QObject::tr( "설정 폴더의 쓰기 권한을 확인한 뒤 다시 시도하세요." ) );
}

bool ConfirmTrust( QWidget* Parent, const Candidate& Info )
{
    const auto Path = Info.bare_ ? Info.gitDirectory_ : Info.workTree_;
    if( Path.isEmpty() ) return false;
    storage::Error Error;
    Error.code_ = code::Untrusted;
    const auto Text = Describe( Error );
    if( !setup::Ask( Parent, Text.title_, setup::TrustSubtitle( Info ), Text.detail_,
                     QObject::tr( "신뢰 안 함(&N)" ), QObject::tr( "이 저장소 신뢰(&T)" ), setup::Prompt::Trust,
                     QObject::tr( "이 경로만 HyperCommander에서 허용합니다. 설정 › 도구 › Git에서 언제든 뺄 수 있습니다.\n%1" )
                         .arg( QDir::toNativeSeparators( Path ) ) ) ) return false;
    if( RepositoryRegistry::Shared().Trust( Path ) ) return true;
    setup::ShowTrustFailure( Parent );
    return false;
}
}
