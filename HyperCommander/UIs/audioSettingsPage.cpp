#include "stdafx.h"
#include "audioSettingsPage.hpp"

/// 모듈
/// UIs
#include "audioControlRow.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/audio/audioQueue.hpp"
#include "UniqueLibs/audio/loudnessStore.hpp"
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리
/// 외부 라이브러리
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>
#include <QtWidgets>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui
{
    namespace
    {
        // 카드 자체의 최소 폭이 창을 다시 넓히지 않도록 스크롤 영역의 실제 폭을 본다.
        class CardRows final : public QObject
        {
        public:
            CardRows( QWidget* Viewport, QFormLayout* Form ) : QObject( Form ), form_( Form )
            {
                Viewport->installEventFilter( this );
            }

        private:
            bool eventFilter( QObject* Object, QEvent* Event ) override
            {
                if( Event->type() == QEvent::Resize || Event->type() == QEvent::LayoutRequest || Event->type() == QEvent::Show )
                {
                    using namespace fm::ui::cardform;
                    int FieldWidth = 400;
                    for( int I = 0; I < form_->rowCount(); ++I )
                        if( auto* Field = form_->itemAt( I, QFormLayout::FieldRole ) )
                            FieldWidth = std::max( FieldWidth, Field->minimumSize().width() );
                    const int Width = static_cast<QWidget*>( Object )->width();
                    const int Required = FieldWidth + kLabelWidth + kColumnGap + 2 * ( kMargin + 1 );
                    const auto Policy = Width < Required ? QFormLayout::WrapAllRows : QFormLayout::DontWrapRows;
                    if( form_->rowWrapPolicy() != Policy ) form_->setRowWrapPolicy( Policy );
                }
                return false;
            }

            QFormLayout* form_;
        };

        class MethodCombo final : public QComboBox
        {
        public:
            using QComboBox::QComboBox;
        protected:
            // 페이지를 스크롤하는 동안 포인터가 콤보 위를 지나도 선택을 바꾸지 않는다.
            void wheelEvent( QWheelEvent* Event ) override { Event->ignore(); }
        };

        QLabel* Help( QWidget* Parent, const QString& Text, int Indent = 0 )
        {
            auto* Label = new QLabel( Text, Parent );
            Label->setWordWrap( true );
            Label->setContentsMargins( Indent, 0, 0, 0 );
            return Label;
        }

        QCheckBox* Check( QWidget* Parent, const QString& Name, const QString& Text )
        {
            auto* Box = new fm::ui::WrapCheckBox( Text, Parent );
            Box->setObjectName( Name );
            Box->setMinimumHeight( 32 );
            Box->setAccessibleName( Text );
            return Box;
        }
    }

    AudioSettingsPage::AudioSettingsPage( QWidget* Parent ) : QWidget( Parent )
    {
        setObjectName( "hc.settings.audio" );
        auto* Layout = new QVBoxLayout( this );
        auto* Header = new fm::ui::DialogHeader( this );
        Header->setTitle( tr( "오디오 도구" ) );
        Header->setSubtitle( tr( "파일 패널의 오디오 재생과 음량 평준화를 설정합니다. 변경은 적용/확인 후 반영합니다." ) );
        Header->setSubtitleWrap( true );

        auto* Scroll = new QScrollArea( this );
        Scroll->setObjectName( "hc.settings.audio.scroll" );
        Scroll->setWidgetResizable( true );
        Scroll->setFrameShape( QFrame::NoFrame );
        Layout->addWidget( Scroll, 1 );
        auto* Body = new QWidget;
        Scroll->setWidget( Body );
        auto* Cards = new QVBoxLayout( Body );
        Cards->setContentsMargins( 0, 0, 0, 0 );
        Cards->setSpacing( fm::ui::cardform::kCardGap );
        // 최소 높이에서는 제목과 부제까지 함께 스크롤해야 본문을 조작할 수 있다.
        Cards->addWidget( Header );
        const auto CheckCard = [Body, Cards]( const QString& Title ) {
            auto* Card = new fm::ui::Card( Title, Body );
            Cards->addWidget( Card );
            auto* Rows = new QVBoxLayout( Card );
            Rows->setContentsMargins( 16, 16, 16, 16 );
            Rows->setSpacing( 0 );
            return Rows;
        };
        auto* Start = CheckCard( tr( "재생 시작" ) );
        openInternally_ = Check( Start->parentWidget(), "hc.settings.audio.openInternally", tr( "Enter·두 번 클릭으로 오디오를 제목표시줄에서 재생" ) );
        Start->addWidget( openInternally_ );
        Start->addWidget( Help( Start->parentWidget(), tr( "끄면 Enter·두 번 클릭은 연결 프로그램을 엽니다. Ctrl+Alt+위쪽 화살표(재생/일시정지)와 도구 메뉴의 오디오 도구는 항상 쓸 수 있습니다." ), 24 ) );
        Start->addSpacing( 8 );
        autoNext_ = Check( Start->parentWidget(), "hc.settings.audio.autoNext", tr( "곡이 끝나면 대기열의 다음 곡 재생" ) );
        Start->addWidget( autoNext_ );
        auto* Normalization = normalizationCard( Body );
        Cards->addWidget( Normalization );
        auto* Display = CheckCard( tr( "파일 패널 표시" ) );
        animate_ = Check( Display->parentWidget(), "hc.settings.audio.animateNowPlaying", tr( "재생 중인 파일 아이콘의 막대를 움직임" ) );
        Display->addWidget( animate_ );
        Display->addWidget( Help( Display->parentWidget(), tr( "끄면 정지된 막대로 표시합니다. 창이 비활성이거나 최소화되어 있으면 켜 두어도 움직이지 않습니다." ), 24 ) );

        auto* Files = new fm::ui::Card( tr( "대상 파일" ), Body );
        auto* Form = new QFormLayout( Files );
        fm::ui::setupFixedCardForm( Form );
        Form->setRowWrapPolicy( QFormLayout::WrapLongRows );
        extensions_ = new QLineEdit( Files );
        extensions_->setObjectName( "hc.settings.audio.extensions" );
        extensions_->setClearButtonEnabled( true );
        extensions_->setToolTip( tr( "쉼표로 구분합니다. 비우면 기본 목록을 씁니다." ) );
        auto* Reset = new QPushButton( tr( "기본값" ), Files );
        Reset->setObjectName( "hc.settings.audio.resetExtensions" );
        Reset->setAutoDefault( false );
        auto* ExtensionRow = new QHBoxLayout;
        ExtensionRow->setSpacing( 8 );
        ExtensionRow->addWidget( extensions_, 1 );
        ExtensionRow->addWidget( Reset );
        Form->addRow( tr( "확장자" ), ExtensionRow );
        limit_ = new QSpinBox( Files );
        limit_->setObjectName( "hc.settings.audio.materializeLimit" );
        limit_->setRange( 16, 8192 );
        limit_->setSuffix( tr( " MiB" ) );
        limit_->setSingleStep( 64 );
        limit_->setMaximumWidth( 160 );
        auto* LimitRow = new QVBoxLayout;
        LimitRow->setSpacing( 4 );
        LimitRow->addWidget( limit_ );
        LimitRow->addWidget( Help( Files, tr( "압축 파일과 플러그인 위치의 오디오는 임시 파일로 꺼내 재생하고, 다음 곡·정지·종료 때 지웁니다." ) ) );
        Form->addRow( tr( "압축 파일·플러그인 위치에서 꺼낼 최대 크기" ), LimitRow );
        Cards->addWidget( Files );
        new CardRows( Scroll->viewport(), Form );
        new CardRows( Scroll->viewport(), static_cast<QFormLayout*>( Normalization->layout() ) );
        Cards->addStretch( 1 );
        connect( Reset, &QPushButton::clicked, this, [this] { extensions_->setText( audio::DefaultExtensionText() ); changed(); } );
        for( auto* Box : { openInternally_, autoNext_, animate_ } )
            connect( Box, &QCheckBox::toggled, this, [this] { changed(); } );
        connect( extensions_, &QLineEdit::textEdited, this, [this] { changed(); } );
        connect( limit_, &QSpinBox::valueChanged, this, [this] { changed(); } );
    }

    QWidget* AudioSettingsPage::normalizationCard( QWidget* Parent )
    {
        auto* Card = new fm::ui::Card( tr( "음량 평준화" ), Parent );
        Card->setObjectName( "hc.settings.audio.normalization" );
        auto* Form = new QFormLayout( Card );
        fm::ui::setupFixedCardForm( Form );
        Form->setRowWrapPolicy( QFormLayout::WrapLongRows );
        Form->setVerticalSpacing( 12 );
        auto* First = new AudioControlRow( 0, 2 );
        auto* Intro = new QVBoxLayout;
        Intro->setSpacing( 4 );
        normalize_ = new fm::ui::Switch( Card );
        normalize_->setObjectName( "hc.settings.audio.normalize" );
        normalize_->setAccessibleName( Card->title() );
        auto* Caption = new QLabel( tr( "곡마다 다른 음량을 비슷하게 맞춤" ), Card );
        Caption->setBuddy( normalize_ );
        Caption->setWordWrap( true );
        Intro->addWidget( Caption );
        Intro->addWidget( Help( Card, tr( "곡마다 재생 볼륨만 조절합니다. 곡 안의 강약과 음악 파일은 바꾸지 않습니다." ) ) );
        First->addLayout( Intro, 1 );
        First->addWidget( normalize_, 0, Qt::AlignRight | Qt::AlignVCenter );
        Form->addRow( First );

        const auto Field = [Form, Card]( const QString& Title, QWidget* Control, const QString& Name ) {
            Control->setObjectName( Name );
            Control->setAccessibleName( Title );
            auto* Label = new QLabel( Title, Card );
            Label->setBuddy( Control );
            Label->setAlignment( Qt::AlignLeft | Qt::AlignTop );
            Label->setContentsMargins( 0, 6, 0, 0 );
            auto* Row = new QVBoxLayout;
            Row->setSpacing( 4 );
            Row->addWidget( Control );
            auto* Hint = Help( Card, {} );
            Hint->setObjectName( Name + "Help" );
            Row->addWidget( Hint );
            Form->addRow( Label, Row );
            return Hint;
        };
        method_ = new MethodCombo( Card );
        method_->setMaximumWidth( 400 );
        method_->addItems( { tr( "ReplayGain 태그 우선, 없으면 직접 측정" ), tr( "ReplayGain 태그만 사용" ), tr( "항상 직접 측정" ) } );
        methodHelp_ = Field( tr( "맞추는 방법" ), method_, "hc.settings.audio.normalizeMethod" );
        target_ = new fm::ui::SegmentedControl( { tr( "작게 −18" ), tr( "보통 −16" ), tr( "크게 −14" ) }, Card );
        targetHelp_ = Field( tr( "목표 음량(LUFS)" ), target_, "hc.settings.audio.normalizeTarget" );
        scope_ = new fm::ui::SegmentedControl( { tr( "자동" ), tr( "곡" ), tr( "앨범" ) }, Card );
        scopeHelp_ = Field( tr( "맞추는 단위" ), scope_, "hc.settings.audio.normalizeScope" );
        for( auto* Group : { target_, scope_ } )
        {
            for( auto* Button : Group->findChildren<QPushButton*>() )
                Button->setAccessibleName( tr( "%1, %2" ).arg( Group->accessibleName(), Button->text() ) );
            Group->setSingleTabStop( true );
            Group->setSizePolicy( QSizePolicy::Maximum, QSizePolicy::Fixed );
        }
        network_ = Check( Card, "hc.settings.audio.normalizeNetwork", tr( "네트워크 위치의 곡도 측정" ) );
        auto* Network = new QVBoxLayout;
        Network->setSpacing( 0 );
        Network->addWidget( network_ );
        networkHelp_ = Help( Card, {}, 24 );
        networkHelp_->setObjectName( "hc.settings.audio.normalizeNetworkHelp" );
        Network->addWidget( networkHelp_ );
        auto* NetworkField = new QWidget( Card );
        Network->setContentsMargins( 0, 0, 0, 0 );
        NetworkField->setLayout( Network );
        fm::ui::addFieldRow( Form, NetworkField );

        auto* History = new QVBoxLayout;
        History->setSpacing( 4 );
        auto* Buttons = new QHBoxLayout;
        Buttons->setSpacing( 8 );
        count_ = new QLabel( Card );
        count_->setObjectName( "hc.settings.audio.historyCount" );
        count_->setAccessibleName( tr( "측정 기록" ) );
        count_->setMinimumWidth( std::max( 80, count_->fontMetrics().horizontalAdvance( tr( "기록 없음" ) ) ) );
        count_->setProperty( "hc.settings.skipIndex", true );
        clear_ = new QPushButton( tr( "기록 지우기" ), Card );
        clear_->setObjectName( "hc.settings.audio.clearHistory" );
        clear_->setAccessibleName( tr( "측정 기록 지우기" ) );
        clear_->setToolTip( tr( "측정 기록을 바로 지웁니다. 취소해도 되돌릴 수 없습니다." ) );
        clear_->setAutoDefault( false );
        clear_->setEnabled( false );
        Buttons->addWidget( count_ );
        Buttons->addWidget( clear_ );
        Buttons->addStretch();
        History->addLayout( Buttons );
        History->addWidget( Help( Card, tr( "잰 값은 HyperCommander 안에만 저장하고, 다음 재생부터 다시 재지 않습니다." ) ) );
        auto* HistoryLabel = new QLabel( tr( "측정 기록" ), Card );
        HistoryLabel->setAlignment( Qt::AlignLeft | Qt::AlignTop );
        HistoryLabel->setContentsMargins( 0, 6, 0, 0 );
        Form->addRow( HistoryLabel, History );
        connect( clear_, &QPushButton::clicked, this, [this] { refreshHistory( true ); } );
        const auto Update = [this] { refreshNormalization(); changed(); };
        connect( normalize_, &QCheckBox::toggled, this, Update );
        connect( method_, &QComboBox::currentIndexChanged, this, Update );
        connect( target_, &fm::ui::SegmentedControl::currentIndexChanged, this, Update );
        connect( scope_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this, Update]( int Index ) {
            tagScope_ = audio::NormalizeScope( Index );
            Update();
        } );
        connect( network_, &QCheckBox::toggled, this, Update );
        return Card;
    }

    void AudioSettingsPage::refreshNormalization()
    {
        using namespace audio;
        const bool On = normalize_->isChecked();
        const auto Method = NormalizeMethod( method_->currentIndex() );
        const bool Measure = Method == NormalizeMethod::Measure;
        const bool Only = Method == NormalizeMethod::TagOnly;
        const QSignalBlocker Scope( scope_ );
        scope_->setCurrentIndex( int( Measure ? NormalizeScope::Track : tagScope_ ) );
        // 공용 콤보와 분할 단추는 팔레트 대신 스타일이 비활성 글자를 직접 그린다.
        const auto Enable = []( QWidget* Field, bool Enabled ) {
            Field->setEnabled( Enabled );
            if( Enabled ) Field->setGraphicsEffect( nullptr );
            else if( !Field->graphicsEffect() )
            {
                auto* Effect = new QGraphicsOpacityEffect( Field );
                Effect->setOpacity( 0.5 );
                Field->setGraphicsEffect( Effect );
            }
        };
        Enable( method_, On );
        methodHelp_->setEnabled( On );
        Enable( target_, On );
        targetHelp_->setEnabled( On );
        Enable( scope_, On && !Measure );
        scopeHelp_->setEnabled( On && !Measure );
        network_->setEnabled( On && !Only );
        networkHelp_->setEnabled( On && !Only );
        for( auto* Label : normalize_->parentWidget()->findChildren<QLabel*>() )
            if( Label->buddy() ) Label->setEnabled( Label->buddy()->isEnabled() );

        methodHelp_->setText( Measure ? tr( "ReplayGain 태그를 쓰지 않고 모든 곡을 같은 방법으로 잽니다." ) :
            Only ? tr( "태그가 없는 곡은 원래 음량으로 재생합니다." ) :
                   tr( "태그가 있으면 바로 적용하고, 태그가 없는 곡만 음량을 잽니다." ) );
        targetHelp_->setText( target_->currentIndex() == 0 ? tr( "ReplayGain과 같은 기준입니다. 지금보다 작게 들리고, 조용한 곡도 잘 맞습니다." ) :
            target_->currentIndex() == 2 ? tr( "지금 음량과 가장 비슷합니다. 볼륨을 크게 올리면 조용한 곡은 목표보다 작게 들릴 수 있습니다." ) :
                                          tr( "대부분의 곡이 지금보다 조금 작게 들립니다." ) );
        scopeHelp_->setText( Measure ? tr( "직접 측정할 때는 곡 단위로 맞춥니다." ) :
            tagScope_ == NormalizeScope::Track ? tr( "모든 곡을 비슷한 음량으로 맞춥니다. 앨범 안의 음량 차이도 없어집니다." ) :
            tagScope_ == NormalizeScope::Album ? tr( "앨범 안의 음량 차이를 그대로 둡니다. 앨범 태그가 없는 곡은 곡 단위로 맞춥니다." ) :
                                                tr( "앨범을 순서대로 들을 때는 앨범 단위로, 그 밖에는 곡 단위로 맞춥니다." ) );
        networkHelp_->setText( Only ? tr( "태그만 사용할 때는 음량을 재지 않습니다." ) :
            network_->isChecked() ? tr( "처음 재생할 때는 일부만 읽어 빠르게 추정합니다." ) :
            Measure ? tr( "네트워크 위치의 곡은 원래 음량으로 재생합니다." ) :
                      tr( "네트워크 위치의 태그 없는 곡은 원래 음량으로 재생합니다." ) );
    }

    void AudioSettingsPage::showEvent( QShowEvent* Event )
    {
        QWidget::showEvent( Event );
        if( !historyBusy_ ) refreshHistory( false );
    }

    void AudioSettingsPage::refreshHistory( bool Clear )
    {
        // 설정 초안과 별개로 실행한다. 창이 먼저 닫혀도 지우기는 끝까지 진행한다.
        // 지우기 단추가 비활성화돼도 포커스를 같은 줄에 남긴다.
        if( clear_->hasFocus() ) count_->setFocus( Qt::OtherFocusReason );
        historyBusy_ = true;
        clear_->setEnabled( false );
        auto* Watcher = new QFutureWatcher<int>( this );
        connect( Watcher, &QFutureWatcher<int>::finished, this, [this, Watcher] {
            const int Count = Watcher->result();
            Watcher->deleteLater();
            historyBusy_ = false;
            count_->setText( Count < 0 ? tr( "기록을 지우지 못함" ) : Count == 0 ? tr( "기록 없음" ) :
                             tr( "%1곡" ).arg( QLocale().toString( Count ) ) );
            clear_->setEnabled( Count != 0 );
        } );
        Watcher->setFuture( QtConcurrent::run( [Clear] {
            const audio::LoudnessStore Store;
            if( Clear && !Store.Clear() ) return -1;
            return Store.Count();
        } ) );
    }

    void AudioSettingsPage::Load( const QJsonObject& Audio, bool OpenInternally )
    {
        const QSignalBlocker A( openInternally_ ), B( autoNext_ ), C( limit_ ), D( animate_ );
        const QSignalBlocker E( normalize_ ), F( method_ ), G( target_ ), H( network_ );
        const auto Defaults = defaults::AudioPreview();
        openInternally_->setChecked( OpenInternally );
        autoNext_->setChecked( Audio.value( "autoNext" ).toBool( Defaults["autoNext"].toBool() ) );
        animate_->setChecked( Audio.value( "animateNowPlaying" ).toBool( Defaults["animateNowPlaying"].toBool() ) );
        extensions_->setText( audio::ParseExtensions( Audio.value( "extensions" ).toString( Defaults["extensions"].toString() ) ).join( ", " ) );
        extensions_->setCursorPosition( 0 );
        limit_->setValue( Audio.value( "materializeLimitMiB" ).toInt( Defaults["materializeLimitMiB"].toInt() ) );
        normalize_->setChecked( Audio.value( "normalize" ).toBool( Defaults["normalize"].toBool() ) );
        method_->setCurrentIndex( int( audio::NormalizeMethodFromName( Audio.value( "normalizeMethod" ).toString() ) ) );
        const int Target = Audio.value( "normalizeTarget" ).toInt();
        target_->setCurrentIndex( Target == -18 ? 0 : Target == -14 ? 2 : 1 );
        tagScope_ = audio::NormalizeScopeFromName( Audio.value( "normalizeScope" ).toString() );
        network_->setChecked( Audio.value( "normalizeNetwork" ).toBool( Defaults["normalizeNetwork"].toBool() ) );
        refreshNormalization();
    }

    QJsonObject AudioSettingsPage::Save( QJsonObject Audio ) const
    {
        // 재생 중 세션이 저장한 볼륨·반복 등은 그대로 둔다.
        const auto Extensions = audio::ParseExtensions( extensions_->text() );
        Audio["extensions"] = Extensions.isEmpty() ? audio::DefaultExtensionText() : Extensions.join( "," );
        Audio["autoNext"] = autoNext_->isChecked();
        Audio["animateNowPlaying"] = animate_->isChecked();
        Audio["materializeLimitMiB"] = limit_->value();
        Audio["normalize"] = normalize_->isChecked();
        Audio["normalizeMethod"] = audio::NormalizeMethodName( audio::NormalizeMethod( method_->currentIndex() ) );
        Audio["normalizeTarget"] = -18 + 2 * target_->currentIndex();
        Audio["normalizeScope"] = audio::NormalizeScopeName( tagScope_ );
        Audio["normalizeNetwork"] = network_->isChecked();
        return Audio;
    }

    bool AudioSettingsPage::OpenInternally() const { return openInternally_->isChecked(); }
}
