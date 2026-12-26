#include "stdafx.h"
#include "audioPopover.hpp"

/// 모듈

/// UIs
#include "audioTitleWidget.hpp"
#include "audioControlRow.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/audio/audioSession.hpp"
#include "UniqueLibs/qtPopupPanel.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Switch.h>
#include <fmwidgets/WrapCheckBox.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui
{
    namespace
    {
        class QueueDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;

        private:
            void initStyleOption( QStyleOptionViewItem* Option, const QModelIndex& Index ) const override
            {
                QStyledItemDelegate::initStyleOption( Option, Index );
                // 현재 곡이 아닌 행에도 아이콘 폭을 남긴다. 행 바탕은 끝까지 칠하도록 들여쓰기도 아이콘 폭에 넣는다.
                Option->features |= QStyleOptionViewItem::HasDecoration;
                Option->decorationSize = QSize( 23, 16 );
                Option->decorationAlignment = Qt::AlignCenter;
            }
        };

        QString SizeText( std::uint64_t Bytes )
        {
            return Bytes >= 1024 * 1024 ? QString( "%1 MB" ).arg( Bytes / 1048576.0, 0, 'f', 1 ) : QString( "%1 KB" ).arg( std::max<std::uint64_t>( 1, Bytes / 1024 ) );
        }

        // 태그에 표지가 없으면 같은 폴더의 cover·folder·front 그림을 쓴다(로컬 경로만).
        QImage FolderCover( const QString& Folder )
        {
            if( Folder.isEmpty() ) return {};
            const QDir Directory( Folder );
            for( const auto& Name : Directory.entryList( { "cover.*", "folder.*", "front.*" }, QDir::Files, QDir::Name ) )
            {
                QImageReader Reader( Directory.filePath( Name ) );
                if( !Reader.canRead() ) continue;
                Reader.setScaledSize( Reader.size().scaled( 112, 112, Qt::KeepAspectRatio ) );
                if( const auto Image = Reader.read(); !Image.isNull() ) return Image;
            }
            return {};
        }
    }

    AudioPopover::AudioPopover( hc::audio::AudioSession* Session, QWidget* Parent )
        : QFrame( Parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint ), session_( Session )
    {
        setObjectName( "hc.audio.popover" ); setAccessibleName( tr( "재생 정보" ) );
        setAttribute( Qt::WA_TranslucentBackground );
        auto* Layout = new QVBoxLayout( this );
        Layout->setContentsMargins( ShadowMargins + QMargins( 17, 17, 17, 11 ) );
        Layout->setSpacing( 12 );

        auto* Header = new QHBoxLayout; Header->setSpacing( 12 );
        cover_ = new QLabel( this ); cover_->setFixedSize( 56, 56 ); cover_->setAlignment( Qt::AlignCenter ); cover_->setObjectName( "hc.audio.cover" );
        auto* Texts = new QVBoxLayout; Texts->setSpacing( 2 );
        title_ = new QLabel( this ); title_->setTextFormat( Qt::PlainText );
        folder_ = new QLabel( this ); folder_->setTextFormat( Qt::PlainText ); folder_->setForegroundRole( QPalette::PlaceholderText );
        format_ = new QLabel( this ); format_->setTextFormat( Qt::PlainText ); format_->setForegroundRole( QPalette::PlaceholderText );
        Texts->addWidget( title_ ); Texts->addWidget( folder_ ); Texts->addWidget( format_ );
        Header->addWidget( cover_ ); Header->addLayout( Texts, 1 );
        Layout->addLayout( Header );
        Layout->addSpacing( 2 );

        seek_ = new AudioSeekBar( this ); seek_->setObjectName( "hc.audio.popover.seek" ); seek_->setFixedHeight( 18 );
        position_ = new QLabel( this ); remaining_ = new QLabel( this ); remaining_->setAlignment( Qt::AlignRight );
        for( auto* Label : { position_, remaining_ } ) { Label->setForegroundRole( QPalette::PlaceholderText ); }
        auto* Times = new QHBoxLayout; Times->addWidget( position_ ); Times->addStretch(); Times->addWidget( remaining_ );
        auto* TrackRow = new AudioControlRow( 5, 5 );
        TrackRow->addWidget( seek_ );
        auto* Seek = new QVBoxLayout; Seek->setSpacing( 2 ); Seek->addLayout( TrackRow ); Seek->addLayout( Times );
        Layout->addLayout( Seek );

        const auto Tool = [ this ]( const char* Name, const QString& Text, int Size ) {
            auto* Button = new QToolButton( this ); Button->setObjectName( Name ); Button->setAccessibleName( Text ); Button->setToolTip( Text );
            Button->setAutoRaise( true ); Button->setFixedSize( Size, Size ); Button->setIconSize( QSize( 14, 14 ) ); return Button;
        };
        repeat_ = Tool( "hc.audio.repeat", tr( "반복" ), 32 ); repeat_->setCheckable( true );
        prev_ = Tool( "hc.audio.popover.prev", tr( "이전 곡" ), 32 );
        play_ = Tool( "hc.audio.popover.playPause", tr( "재생" ), 40 ); play_->setIconSize( QSize( 36, 36 ) );
        next_ = Tool( "hc.audio.popover.next", tr( "다음 곡" ), 32 );
        shuffle_ = Tool( "hc.audio.shuffle", tr( "무작위 재생" ), 32 ); shuffle_->setCheckable( true );
        volume_ = new QSlider( Qt::Horizontal, this ); volume_->setObjectName( "hc.audio.volumeSlider" ); volume_->setAccessibleName( tr( "볼륨" ) );
        volume_->setRange( 0, 100 ); volume_->setSingleStep( 5 ); volume_->setPageStep( 10 ); volume_->setFixedWidth( 90 );
        volumeText_ = new QLabel( this ); volumeText_->setFixedWidth( 34 );
        auto* Controls = new QHBoxLayout; Controls->setSpacing( 4 );
        for( auto* Button : { repeat_, prev_, play_, next_, shuffle_ } ) Controls->addWidget( Button );
        Controls->addStretch(); Controls->addWidget( volume_ ); Controls->addWidget( volumeText_ );
        Layout->addLayout( Controls );

        const auto Separator = [this]( QVBoxLayout* Rows ) {
            auto* Line = new QFrame( this );
            Line->setFrameShape( QFrame::HLine );
            Line->setFrameShadow( QFrame::Plain );
            Line->setFixedHeight( 1 );
            Line->setForegroundRole( QPalette::Mid );
            Rows->addWidget( Line );
        };
        Separator( Layout );
        auto* Normalization = new AudioControlRow( 0, 2 );
        auto* Labels = new QVBoxLayout;
        Labels->setSpacing( 2 );
        auto* Caption = new QLabel( tr( "음량 평준화" ), this );
        normalize_ = new fm::ui::Switch( this );
        normalize_->setObjectName( "hc.audio.popover.normalize" );
        normalize_->setAccessibleName( Caption->text() );
        Caption->setBuddy( normalize_ );
        gain_ = new QLabel( this );
        gain_->setObjectName( "hc.audio.popover.gain" );
        gain_->setForegroundRole( QPalette::PlaceholderText );
        gain_->setWordWrap( true );
        Labels->addWidget( Caption );
        Labels->addWidget( gain_ );
        Normalization->addLayout( Labels, 1 );
        Normalization->addWidget( normalize_, 0, Qt::AlignVCenter );
        Layout->addLayout( Normalization );
        auto* QueueRows = new QVBoxLayout;
        Separator( QueueRows );
        QueueRows->addSpacing( 8 );
        queueTitle_ = new QLabel( this );
        locate_ = new QPushButton( tr( "패널에서 위치 보기" ), this ); locate_->setObjectName( "hc.audio.locate" ); locate_->setFlat( true ); locate_->setCursor( Qt::PointingHandCursor );
        auto* QueueHeader = new QHBoxLayout; QueueHeader->addWidget( queueTitle_ ); QueueHeader->addStretch(); QueueHeader->addWidget( locate_ );
        QueueRows->setSpacing( 0 );
        QueueRows->addLayout( QueueHeader );
        QueueRows->addSpacing( 4 );
        queue_ = new QListWidget( this ); queue_->setObjectName( "hc.audio.queue" ); queue_->setAccessibleName( tr( "대기열" ) );
        queue_->setItemDelegate( new QueueDelegate( queue_ ) );
        queue_->setUniformItemSizes( true ); queue_->setFrameShape( QFrame::NoFrame );
        QueueRows->addWidget( queue_, 1 );
        Layout->addLayout( QueueRows, 1 );
        const auto RefreshFonts = [this] {
            title_->setFont(fm::style::pixelFont(font(), 15, QFont::DemiBold));
            format_->setFont(fm::style::pixelFont(font(), 11));
            const auto Small = fm::style::withTabularNumbers(fm::style::pixelFont(font(), 11));
            for (auto* Label : {position_, remaining_, volumeText_}) Label->setFont(Small);
            gain_->setFont( fm::style::withTabularNumbers( fm::style::pixelFont( font(), 12 ) ) );
            queueTitle_->setFont(fm::style::pixelFont(font(), 12, QFont::DemiBold));
            locate_->setFont( fm::style::pixelFont( font(), 12 ) );
            locate_->setFixedHeight( std::max( 24, locate_->fontMetrics().height() + 4 ) );
        };
        RefreshFonts();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this, RefreshFonts] {
            RefreshFonts();
            refreshQueue();
            if( isVisible() ) fitToScreen();
        });
        autoNext_ = new fm::ui::WrapCheckBox( tr( "곡이 끝나면 같은 폴더의 다음 오디오 파일 재생" ), this ); autoNext_->setObjectName( "hc.audio.autoNext" );
        QueueRows->addSpacing( 8 );
        QueueRows->addWidget( autoNext_ );

        connect( seek_, &AudioSeekBar::sigSeekRequested, this, [ this ]( qint64 Position ) { if( session_ ) session_->Seek( Position ); } );
        connect( prev_, &QToolButton::clicked, this, [ this ] { if( session_ ) session_->Previous(); } );
        connect( play_, &QToolButton::clicked, this, [ this ] { if( session_ ) session_->PlayPause(); } );
        connect( next_, &QToolButton::clicked, this, [ this ] { if( session_ ) session_->Next(); } );
        connect( repeat_, &QToolButton::clicked, this, [ this ] {
            if( !session_ ) return;
            using hc::audio::RepeatMode;
            const auto Mode = session_->Queue().Repeat();
            session_->SetRepeat( Mode == RepeatMode::Off ? RepeatMode::Folder : Mode == RepeatMode::Folder ? RepeatMode::One : RepeatMode::Off );
        } );
        connect( shuffle_, &QToolButton::clicked, this, [ this ] { if( session_ ) session_->SetShuffle( !session_->Queue().Shuffle() ); } );
        connect( volume_, &QSlider::valueChanged, this, [ this ]( int Value ) { if( session_ && session_->Volume() != Value ) session_->SetVolume( Value ); } );
        connect( normalize_, &QCheckBox::toggled, this, [this]( bool On ) { if( session_ ) session_->SetNormalize( On ); } );
        connect( autoNext_, &QCheckBox::toggled, this, [ this ]( bool Checked ) { if( session_ && session_->AutoNext() != Checked ) session_->SetAutoNext( Checked ); } );
        connect( queue_, &QListWidget::itemActivated, this, [ this ]( QListWidgetItem* Item ) { if( session_ && Item ) session_->SelectTrack( Item->data( Qt::UserRole ).toLongLong() ); } );
        connect( locate_, &QPushButton::clicked, this, [ this ] { hide(); emit sigLocateRequested(); } );
        if( Session )
        {
            connect( Session, &hc::audio::AudioSession::sigTrackChanged, this, &AudioPopover::refreshGain );
            connect( Session, &hc::audio::AudioSession::sigStateChanged, this, &AudioPopover::refreshGain );
            connect( Session, &hc::audio::AudioSession::sigTrackChanged, this, &AudioPopover::refreshTrack );
            connect( Session, &hc::audio::AudioSession::sigStateChanged, this, &AudioPopover::refreshState );
            connect( Session, &hc::audio::AudioSession::sigPositionChanged, this, &AudioPopover::refreshPosition );
            connect( Session, &hc::audio::AudioSession::sigModeChanged, this, &AudioPopover::refreshMode );
        }
    }

    void AudioPopover::paintEvent( QPaintEvent* Event )
    {
        PaintPopupPanel( this, Event );
    }

    void AudioPopover::ShowBelow( QWidget* Anchor )
    {
        refreshTrack(); refreshMode(); refreshState();
        if( Anchor ) setScreen( Anchor->screen() );
        move( ( Anchor ? Anchor->mapToGlobal( QPoint( 0, Anchor->height() + 4 ) ) : QCursor::pos() )
              - QPoint( ShadowMargins.left(), ShadowMargins.top() ) );
        fitToScreen();
        show();
        refreshPosition();
        // 화살표 키가 재생 중인 곡에서 움직이기 시작한다. 지난번에 고른 표시는 남기지 않는다.
        queue_->clearSelection();
        queue_->setCurrentRow( session_ ? int( session_->Queue().CurrentIndex() ) : -1, QItemSelectionModel::NoUpdate );
        queue_->setFocus( Qt::PopupFocusReason );
    }

    void AudioPopover::fitToScreen()
    {
        // 작은 화면에서는 대기열만 줄이고 현재 적용값과 재생 단추는 남긴다.
        const auto Area = screen()->availableGeometry().adjusted( 4, 4, -4, -4 );
        const int Row = std::max( 26, queue_->fontMetrics().height() + 4 );
        queue_->setMinimumHeight( Row );
        queue_->setMaximumHeight( 7 * Row );
        const int Width = std::max( 400 + ShadowMargins.left() + ShadowMargins.right(), layout()->totalMinimumSize().width() );
        const int Height = layout()->totalHeightForWidth( Width );
        resize( Width, std::min( Height, Area.height() ) );
        move( std::max( Area.left(), std::min( x(), Area.right() - width() + 1 ) ),
              std::max( Area.top(), std::min( y(), Area.bottom() - height() + 1 ) ) );
    }

    void AudioPopover::refreshTrack()
    {
        const auto* Track = session_ ? session_->Current() : nullptr;
        if( !Track ) { if( isVisible() ) hide(); return; }
        const auto& Meta = session_->Metadata();
        title_->setText( fontMetrics().elidedText( Meta.title_.isEmpty() ? QFileInfo( Track->name_ ).completeBaseName() : Meta.title_, Qt::ElideRight, 300 ) );
        const auto Folder = QDir::toNativeSeparators( Track->folder_ );
        folder_->setText( folder_->fontMetrics().elidedText( Meta.artist_.isEmpty() ? Folder : Meta.artist_ + QStringLiteral( " · " ) + Folder, Qt::ElideMiddle, 300 ) );
        folder_->setToolTip( Track->path_ );
        QStringList Format;
        Format << ( Meta.codec_.isEmpty() ? QFileInfo( Track->cue_ ? Track->localPath_ : Track->name_ ).suffix().toUpper() : Meta.codec_ );
        if( Meta.bitRate_ > 0 ) Format << tr( "%1 kbps" ).arg( Meta.bitRate_ / 1000 );
        if( Track->size_ ) Format << SizeText( Track->size_ );
        format_->setText( Format.join( QStringLiteral( " · " ) ) );
        auto Cover = Meta.cover_;
        if( Cover.isNull() && !Track->localPath_.isEmpty() ) Cover = FolderCover( QFileInfo( Track->localPath_ ).absolutePath() );
        if( Cover.isNull() ) { cover_->setPixmap( MediaIcon( MediaGlyph::Note, palette().color( QPalette::Highlight ), 24 ).pixmap( 24, 24 ) ); cover_->setStyleSheet( QString( "background:%1;border-radius:4px;" ).arg( palette().color( QPalette::AlternateBase ).name() ) ); }
        else { const auto Dpr = devicePixelRatioF(); auto Pixmap = QPixmap::fromImage( Cover.scaled( QSize( 56, 56 ) * Dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation ) ); Pixmap.setDevicePixelRatio( Dpr ); cover_->setPixmap( Pixmap ); cover_->setStyleSheet( {} ); }
        refreshQueue();
        refreshPosition();
    }

    void AudioPopover::refreshState()
    {
        if( !session_ || !session_->IsActive() ) { if( isVisible() ) hide(); return; }
        const bool Pause = session_->State() == hc::audio::SessionState::Playing || session_->State() == hc::audio::SessionState::Loading || session_->State() == hc::audio::SessionState::Resolving;
        play_->setIcon( MediaDiscIcon( Pause, palette().color( QPalette::Highlight ), palette().color( QPalette::HighlightedText ), 36 ) );
        play_->setAccessibleName( Pause ? tr( "일시정지" ) : tr( "재생" ) ); play_->setToolTip( play_->accessibleName() );
        if( session_->State() == hc::audio::SessionState::Failed ) format_->setText( session_->ErrorText() );
        refreshQueue();
    }

    void AudioPopover::refreshPosition()
    {
        if( !session_ || !isVisible() ) return;
        const auto Position = session_->Position(), Duration = session_->Duration();
        seek_->SetPosition( Position, Duration );
        position_->setText( hc::audio::FormatDuration( Position ) );
        remaining_->setText( Duration > 0 ? QStringLiteral( "-" ) + hc::audio::FormatDuration( std::max<qint64>( 0, Duration - Position ) ) : QString() );
    }

    void AudioPopover::refreshMode()
    {
        if( !session_ ) return;
        const auto Text = palette().color( QPalette::WindowText ), Accent = palette().color( QPalette::Highlight );
        using hc::audio::RepeatMode;
        const auto Repeat = session_->Queue().Repeat();
        repeat_->setChecked( Repeat != RepeatMode::Off );
        repeat_->setIcon( MediaIcon( Repeat == RepeatMode::One ? MediaGlyph::RepeatOne : MediaGlyph::Repeat, Repeat == RepeatMode::Off ? Text : Accent, 14 ) );
        repeat_->setAccessibleName( Repeat == RepeatMode::One ? tr( "한 곡 반복" ) : Repeat == RepeatMode::Folder ? tr( "대기열 반복" ) : tr( "반복 안 함" ) );
        repeat_->setToolTip( repeat_->accessibleName() );
        shuffle_->setChecked( session_->Queue().Shuffle() );
        shuffle_->setIcon( MediaIcon( MediaGlyph::Shuffle, session_->Queue().Shuffle() ? Accent : Text, 14 ) );
        prev_->setIcon( MediaIcon( MediaGlyph::Previous, Text, 14 ) ); next_->setIcon( MediaIcon( MediaGlyph::Next, Text, 14 ) );
        const QSignalBlocker Volume( volume_ ), Auto( autoNext_ );
        volume_->setValue( session_->Volume() ); volumeText_->setText( session_->Muted() ? tr( "음소거" ) : QString( "%1%" ).arg( session_->Volume() ) );
        autoNext_->setChecked( session_->AutoNext() );
        refreshGain();
    }

    void AudioPopover::refreshGain()
    {
        if( !session_ ) return;
        using audio::GainSource;
        const QSignalBlocker Block( normalize_ );
        normalize_->setChecked( session_->Normalization().enabled_ );
        const auto Decision = session_->Gain();
        const auto Applied = session_->DisplayGain();
        QString Text, Source;
        switch( Decision.source_ )
        {
        case GainSource::Off:
            if( !normalize_->isChecked() ) Text = tr( "꺼짐 · 원래 음량" );
            else if( session_->State() == audio::SessionState::Failed ) Text = tr( "측정하지 못함 · 원래 음량" );
            else Text = tr( "재는 중" );
            break;
        case GainSource::Pending:
            Text = session_->State() == audio::SessionState::Playing || session_->State() == audio::SessionState::Paused
                ? tr( "재는 중 · 원래 음량" ) : tr( "재는 중" );
            break;
        case GainSource::NoTag: Text = tr( "태그 없음 · 원래 음량" ); break;
        case GainSource::NetworkSkipped: Text = tr( "네트워크 위치라 재지 않음 · 원래 음량" ); break;
        case GainSource::Failed: Text = tr( "측정하지 못함 · 원래 음량" ); break;
        case GainSource::TagTrack: Source = tr( "ReplayGain 태그 · 곡" ); break;
        case GainSource::TagAlbum: Source = tr( "ReplayGain 태그 · 앨범" ); break;
        case GainSource::Measured: Source = tr( "측정값" ); break;
        case GainSource::Estimated: Source = tr( "빠른 추정" ); break;
        }
        if( !Source.isEmpty() )
        {
            const auto Db = QString::number( std::abs( Applied.gainDb_ ), 'f', 1 );
            const auto Sign = Db == "0.0" ? QString() : Applied.gainDb_ < 0 ? QStringLiteral( "−" ) : QStringLiteral( "+" );
            Text = tr( "%1 dB · %2" ).arg( Sign + Db, Source );
            if( Applied.limited_ ) Text += tr( " · 더 키울 수 없음" );
        }
        if( gain_->text() == Text ) return;
        gain_->setText( Text );
        normalize_->setAccessibleDescription( Text );
        if( isVisible() ) fitToScreen();
    }

    void AudioPopover::refreshQueue()
    {
        if( !session_ ) return;
        const auto& Queue = session_->Queue();
        const bool Cue = Queue.Current() && Queue.Current()->cue_;
        queueTitle_->setText( ( Cue ? tr( "대기열 — 큐시트 트랙 %1개" ) : tr( "대기열 — 이 폴더의 오디오 %1개" ) ).arg( Queue.Size() ) );
        const auto Accent = palette().color( QPalette::Highlight );
        const bool Rebuild = queue_->count() != Queue.Size();
        if( Rebuild ) queue_->clear();
        for( qsizetype Index = 0; Index < Queue.Size(); ++Index )
        {
            const auto& Track = *Queue.At( Index );
            auto* Item = Rebuild ? new QListWidgetItem( queue_ ) : queue_->item( int( Index ) );
            Item->setText( Track.cue_ ? QStringLiteral( "%1. %2" ).arg( Track.cue_->number_, Track.cue_->title_ )
                                     : QFileInfo( Track.name_ ).completeBaseName() );
            Item->setData( Qt::UserRole, qlonglong( Index ) ); Item->setSizeHint( QSize( 0, std::max( 26, queue_->fontMetrics().height() + 4 ) ) );
            const bool Current = Index == Queue.CurrentIndex();
            auto Font = queue_->font(); Font.setBold( Current ); Item->setFont( Font );
            Item->setIcon( Current ? MediaIcon( session_->State() == hc::audio::SessionState::Playing ? MediaGlyph::Volume : MediaGlyph::Pause, Accent, 14 ) : QIcon() );
            Item->setForeground( Current ? Accent : palette().color( QPalette::WindowText ) );
            Item->setToolTip( Track.path_ );
            if( Current ) queue_->scrollToItem( Item );
        }
    }
}
