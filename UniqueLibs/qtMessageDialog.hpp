#pragma once

#include "errorPanelView.hpp"
#include "errorPresentation.hpp"
#include "qtDialogFrame.hpp"

#include <QCoreApplication>
#include <QGridLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>

namespace hc::ui {

namespace detail {
/// Primary follows the dialog's default button; without one, the first accept/yes button.
inline void MarkPrimary( QDialogButtonBox* Box, QPushButton* Default )
{
    if( !Box ) return;
    for( auto* Button : Box->buttons() ) fm::style::setButtonRole( Button, fm::style::ButtonRole::Normal );
    if( Default && Box->buttons().contains( Default ) ) { fm::style::setButtonRole( Default, fm::style::ButtonRole::Primary ); return; }
    for( auto* Button : Box->buttons() ) {
        const auto Role = Box->buttonRole( Button );
        if( Role == QDialogButtonBox::AcceptRole || Role == QDialogButtonBox::YesRole ) { fm::style::setButtonRole( Button, fm::style::ButtonRole::Primary ); return; }
    }
}
}

/// QMessageBox in the product dialog frame (board Prop-*): a header band with a tone glyph and the title,
/// the message in the body and a footer band with the buttons, the default (or accept) button Primary.
/// It stays a QMessageBox, so callers keep its API and tests keep finding it with qobject_cast<QMessageBox*>.
/// The frame is applied just before the first show, after the caller has set text, buttons and details; QMessageBox
/// then sizes itself from that layout. It must be in place before the show event: widgets that get a new parent
/// while the window is being shown become visible only later, and Windows has already activated the window by then,
/// so Qt finds no visible default button and leaves the application without a focus widget. The static functions mirror QMessageBox's.
class MessageDialog final : public QMessageBox
{
public:
    using QMessageBox::QMessageBox;

    static StandardButton information( QWidget* Parent, const QString& Title, const QString& Text, StandardButtons Buttons = Ok, StandardButton Default = NoButton )
    { return ask( Information, Parent, Title, Text, Buttons, Default ); }
    static StandardButton warning( QWidget* Parent, const QString& Title, const QString& Text, StandardButtons Buttons = Ok, StandardButton Default = NoButton )
    { return ask( Warning, Parent, Title, Text, Buttons, Default ); }
    static StandardButton critical( QWidget* Parent, const QString& Title, const QString& Text, StandardButtons Buttons = Ok, StandardButton Default = NoButton )
    { return ask( Critical, Parent, Title, Text, Buttons, Default ); }
    static StandardButton question( QWidget* Parent, const QString& Title, const QString& Text, StandardButtons Buttons = StandardButtons( Yes | No ), StandardButton Default = NoButton )
    { return ask( Question, Parent, Title, Text, Buttons, Default ); }

    static void about( QWidget* Parent, const QString& Title, const QString& Text )
    { MessageDialog Box( NoIcon, Title, Text, Ok, Parent ); Box.exec(); }

    /// Korean labels for the standard buttons, for callers that relied on relabelling them (ShowMSGBox).
    void TranslateStandardButtons()
    {
        const auto Tr = []( const char* Text ) { return QCoreApplication::translate( "hc::ui::MessageDialog", Text ); };
        const std::pair< StandardButton, const char* > Names[] = {
            { Ok, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "확인") }, { Save, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "저장") }, { SaveAll, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "모두 저장") }, { Open, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "열기") }, { Yes, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "예") }, { YesToAll, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "모두 예") },
            { No, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "아니오") }, { NoToAll, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "모두 아니오") }, { Abort, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "중지") }, { Retry, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "재시도") }, { Ignore, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "무시") },
            { Close, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "닫기") }, { Cancel, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "취소") }, { Apply, QT_TRANSLATE_NOOP("hc::ui::MessageDialog", "적용") } };
        for( const auto& [ Which, Text ] : Names ) if( auto* Button = button( Which ) ) Button->setText( Tr( Text ) );
    }

    /// 오류 화면(Carbon 시안 ④ 대화상자 · er-04b · er-06): 머리 = 무엇이(제목) + Subtitle, 본문 = 공용 오류 패널(왜 · 영향 ·
    /// 원본/대상 줄 · 접힌 세부 정보와 복사), 바닥 = 기존 단추. text() · informativeText() 는 호출자가 둔 값 그대로 남고
    /// (자동화 · 기존 호출자 호환) 화면에는 패널이 대신 보인다. 보이기 전에 부른다. 돌려준 패널에 원본 · 대상 줄을 더할 수 있다.
    fm::ui::ErrorPanel* SetErrorScreen( const ErrorScreen& Screen, const QString& Subtitle = {} )
    {
        if( !errorPanel_ ) {
            errorPanel_ = new fm::ui::ErrorPanel( fm::ui::ErrorPanel::Dialog, this );
            errorPanel_->setObjectName( QStringLiteral( "hc.dialog.error" ) );
            errorPanel_->hide();
        }
        ApplyErrorScreen( errorPanel_, Screen );
        errorTitle_ = Screen.title_; errorSubtitle_ = Subtitle;
        if( auto* Header = findChild< fm::ui::DialogHeader* >( QStringLiteral( "hc.dialog.header" ) ) ) { Header->setTitle( errorTitle_ ); Header->setSubtitle( errorSubtitle_ ); }
        return errorPanel_;
    }
    fm::ui::ErrorPanel* ErrorPanel() const { return errorPanel_; }

    void setVisible( bool Visible ) override
    {
        // The header band becomes the title bar, so the window is created without the Windows frame.
        if( Visible && !framed_ ) {
            if( !testAttribute( Qt::WA_WState_Created ) ) setWindowFlag( Qt::FramelessWindowHint );
            frame();
        }
        QMessageBox::setVisible( Visible );
    }

protected:
    void showEvent( QShowEvent* Event ) override
    {
        QMessageBox::showEvent( Event );     // may add the automatic OK button, then sizes from the framed layout
        fitFrame();
        detail::MarkPrimary( findChild< QDialogButtonBox* >(), defaultButton() );
        // Framing reparents the buttons; restore the caller's default focus.
        if (auto* Default = defaultButton(); Default && Default->isEnabled()) Default->setFocus(Qt::TabFocusReason);
    }

    void changeEvent(QEvent* Event) override
    {
        // QMessageBox refreshes its icon on StyleChange by rebuilding its top-level
        // grid. Once framed, that layout belongs to the product header, body and footer.
        if (framed_ && Event->type() == QEvent::StyleChange) {
            QDialog::changeEvent(Event);
            return;
        }
        QMessageBox::changeEvent(Event);
    }

    bool event(QEvent* Event) override
    {
        const auto Handled = QMessageBox::event(Event);
        // Details expansion and translated button labels can run updateSize again.
        if (framed_ && Event->type() == QEvent::LayoutRequest) fitFrame();
        return Handled;
    }

private:
    void fitFrame()
    {
        if (fitting_ || !layout()) return;
        fitting_ = true;
        layout()->activate();
        const auto Width = qMax(errorPanel_ ? 640 : 560, layout()->totalMinimumSize().width());
        const auto Height = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(Width) : layout()->totalSizeHint().height();
        setFixedSize(Width, Height);
        fitting_ = false;
    }
    static StandardButton ask( Icon Kind, QWidget* Parent, const QString& Title, const QString& Text, StandardButtons Buttons, StandardButton Default )
    {
        MessageDialog Box( Kind, Title, Text, Buttons, Parent );
        if( Default != NoButton ) Box.setDefaultButton( Default );
        if( Box.exec() == -1 ) return Cancel;
        return Box.standardButton( Box.clickedButton() );
    }
    void frame()
    {
        framed_ = true;
        if( objectName().isEmpty() ) setObjectName( QStringLiteral( "hc.messageDialog" ) );
        const auto Text = text();
        if (Text.startsWith(QLatin1String("win32:")) || Text.startsWith(QLatin1String("hresult:"))) {
            const auto Error = DescribeError(Text);
            if (Error.nativeCode_) setText(Error.MessageWithCode());
        }
        fm::ui::glyph::Glyph Glyph = fm::ui::glyph::Info; auto Tone = fm::ui::DialogHeader::Info;
        if( icon() == Warning ) { Glyph = fm::ui::glyph::Warning; Tone = fm::ui::DialogHeader::Warn; }
        else if( icon() == Critical ) { Glyph = fm::ui::glyph::Warning; Tone = fm::ui::DialogHeader::Danger; }
        else if( icon() == NoIcon ) { Glyph = fm::ui::glyph::App; Tone = fm::ui::DialogHeader::Mute; }
        // The header glyph replaces the large message icon.
        if( auto* IconLabel = findChild< QLabel* >( QStringLiteral( "qt_msgboxex_icon_label" ) ) ) IconLabel->hide();
        // QMessageBox reserves an icon/indent column even after hiding the icon.
        // Let the text use the whole body instead of stretching that empty column.
        if (auto* Grid = qobject_cast<QGridLayout*>(layout())) {
            const auto Columns = Grid->columnCount();
            for (int Column = 0; Column < Columns; ++Column) {
                Grid->setColumnMinimumWidth(Column, 0); Grid->setColumnStretch(Column, 0);
            }
            for (const auto* Name : {"qt_msgbox_label", "qt_msgbox_informativelabel"}) {
                if (auto* Label = findChild<QLabel*>(QString::fromLatin1(Name))) {
                    if (Grid->indexOf(Label) < 0) continue;
                    int Row, Column, RowSpan, ColumnSpan;
                    Grid->getItemPosition(Grid->indexOf(Label), &Row, &Column, &RowSpan, &ColumnSpan);
                    Grid->removeWidget(Label); Grid->addWidget(Label, Row, 0, RowSpan, Columns);
                    Label->setWordWrap(true);
                }
            }
            // QMessageBox sizes from its label after framing. Keep the body width
            // in the layout so that title, recovery text and footer stay readable.
            // 오류 화면: 메시지 글 대신 오류 패널(설명 · 영향 · 세부 정보). 글 칸은 API 로만 남긴다.
            if (errorPanel_) {
                for (const auto* Name : {"qt_msgbox_label", "qt_msgbox_informativelabel"})
                    if (auto* Label = findChild<QLabel*>(QString::fromLatin1(Name))) Label->hide();
                Grid->addWidget(errorPanel_, Grid->rowCount(), 0, 1, Columns);
                errorPanel_->show();
            }
            Grid->addItem(new QSpacerItem(520, 0, QSizePolicy::Minimum, QSizePolicy::Minimum),
                Grid->rowCount(), 0, 1, Columns);
        }
        // 오류 화면의 머리는 무엇이 안 됐나(제목) + 부제, 빨간 배지(시안 .dicon err).
        if( errorPanel_ ) { Glyph = fm::ui::glyph::Close; Tone = fm::ui::DialogHeader::Danger; }
        auto* Footer = ApplyDialogFrame( this, { errorPanel_ ? errorTitle_ : windowTitle(), errorPanel_ ? errorSubtitle_ : QString(), Glyph } );
        if( auto* Header = findChild< fm::ui::DialogHeader* >( QStringLiteral( "hc.dialog.header" ) ) ) Header->setTone( Tone );
        MoveToFooter( Footer, findChild< QDialogButtonBox* >() );
    }

    bool framed_ = false;
    bool fitting_ = false;
    fm::ui::ErrorPanel* errorPanel_ = nullptr;
    QString errorTitle_, errorSubtitle_;
};

/// QInputDialog in the product dialog frame: header band with the title, the prompt and the field in the body,
/// OK · Cancel in the footer band. It stays a QInputDialog; the static functions mirror QInputDialog's.
class InputDialog final : public QInputDialog
{
public:
    using QInputDialog::QInputDialog;

    static QString getText( QWidget* Parent, const QString& Title, const QString& Label, QLineEdit::EchoMode Mode = QLineEdit::Normal,
                            const QString& Text = {}, bool* Ok = nullptr, Qt::WindowFlags Flags = {}, Qt::InputMethodHints Hints = Qt::ImhNone )
    {
        InputDialog Dialog( Parent, Flags );
        Dialog.setWindowTitle( Title ); Dialog.setLabelText( Label ); Dialog.setTextValue( Text );
        Dialog.setTextEchoMode( Mode ); Dialog.setInputMethodHints( Hints );
        const bool Accepted = Dialog.exec() == QDialog::Accepted; if( Ok ) *Ok = Accepted;
        return Accepted ? Dialog.textValue() : QString();
    }
    static QString getItem( QWidget* Parent, const QString& Title, const QString& Label, const QStringList& Items, int Current = 0, bool Editable = true,
                            bool* Ok = nullptr, Qt::WindowFlags Flags = {}, Qt::InputMethodHints Hints = Qt::ImhNone )
    {
        const QString Initial = Items.value( Current );
        InputDialog Dialog( Parent, Flags );
        Dialog.setWindowTitle( Title ); Dialog.setLabelText( Label ); Dialog.setComboBoxItems( Items ); Dialog.setTextValue( Initial );
        Dialog.setComboBoxEditable( Editable ); Dialog.setInputMethodHints( Hints );
        const bool Accepted = Dialog.exec() == QDialog::Accepted; if( Ok ) *Ok = Accepted;
        return Accepted ? Dialog.textValue() : Initial;
    }

    static QString getMultiLineText( QWidget* Parent, const QString& Title, const QString& Label, const QString& Text = {}, bool* Ok = nullptr,
                                     Qt::WindowFlags Flags = {}, Qt::InputMethodHints Hints = Qt::ImhNone )
    {
        InputDialog Dialog( Parent, Flags );
        Dialog.setOptions( QInputDialog::UsePlainTextEditForTextInput );
        Dialog.setWindowTitle( Title ); Dialog.setLabelText( Label ); Dialog.setTextValue( Text ); Dialog.setInputMethodHints( Hints );
        const bool Accepted = Dialog.exec() == QDialog::Accepted; if( Ok ) *Ok = Accepted;
        return Accepted ? Dialog.textValue() : QString();
    }
    static int getInt( QWidget* Parent, const QString& Title, const QString& Label, int Value = 0, int Minimum = -2147483647, int Maximum = 2147483647,
                       int Step = 1, bool* Ok = nullptr, Qt::WindowFlags Flags = {} )
    {
        InputDialog Dialog( Parent, Flags );
        Dialog.setWindowTitle( Title ); Dialog.setLabelText( Label );
        Dialog.setIntRange( Minimum, Maximum ); Dialog.setIntValue( Value ); Dialog.setIntStep( Step );
        const bool Accepted = Dialog.exec() == QDialog::Accepted; if( Ok ) *Ok = Accepted;
        return Accepted ? Dialog.intValue() : Value;
    }
    static double getDouble( QWidget* Parent, const QString& Title, const QString& Label, double Value = 0, double Minimum = -2147483647,
                             double Maximum = 2147483647, int Decimals = 1, bool* Ok = nullptr, Qt::WindowFlags Flags = {}, double Step = 1 )
    {
        InputDialog Dialog( Parent, Flags );
        Dialog.setWindowTitle( Title ); Dialog.setLabelText( Label ); Dialog.setDoubleDecimals( Decimals );
        Dialog.setDoubleRange( Minimum, Maximum ); Dialog.setDoubleValue( Value ); Dialog.setDoubleStep( Step );
        const bool Accepted = Dialog.exec() == QDialog::Accepted; if( Ok ) *Ok = Accepted;
        return Accepted ? Dialog.doubleValue() : Value;
    }

    void setVisible( bool Visible ) override
    {
        if( Visible && !framed_ ) {
            framed_ = true;
            if( !testAttribute( Qt::WA_WState_Created ) ) setWindowFlag( Qt::FramelessWindowHint );
            // QInputDialog builds its layout on demand; ask for it here so the frame is in place before the show event (see MessageDialog).
            (void)QInputDialog::sizeHint();
            if( objectName().isEmpty() ) setObjectName( QStringLiteral( "hc.inputDialog" ) );
            auto* Buttons = findChild< QDialogButtonBox* >();
            ApplyDialogFrame( this, Buttons, { windowTitle(), {}, fm::ui::glyph::Rename } );
            detail::MarkPrimary( Buttons, nullptr );
        }
        QInputDialog::setVisible( Visible );
    }

private:
    bool framed_ = false;
};

}
