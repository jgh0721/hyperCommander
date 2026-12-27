#pragma once
/// 모듈

/// UIs
#include "detailClose.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QTabBar>
#include <QTabWidget>

// 시스템 도구 상세 칸(프로세스·서비스·레지스트리·환경 변수)이 함께 쓰는 조각.
// 제목 → 탭 → 이름표와 값의 표 → 아래 단추 줄의 여백과 글자가 네 화면에서 같아야 하므로 한 곳에 둔다.
namespace hc::ui {

// 도구 줄의 작은 단추와 확인란은 글자 12 로 쓴다. 본문 글자로 두면 옆의 보기 전환 단추보다 커진다.
// 화면 글꼴이 바뀌면 다시 맞추고, 그 크기로 자리를 잡는 일은 Then 이 한다.
template <class Fn>
void UseToolFont( QWidget* Row, Fn Then )
{
    const auto Apply = [Row, Then] {
        const auto Font = fm::style::pixelFont( QApplication::font(), 12 );
        for( auto* Each : Row->findChildren<QAbstractButton*>( Qt::FindDirectChildrenOnly ) )
            if( const auto* Button = qobject_cast<fm::ui::Button*>( Each ); Button ? Button->isCompact() : qobject_cast<QCheckBox*>( Each ) != nullptr )
                Each->setFont( Font );
        Then();
    };
    Apply();
    QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Row, Apply );
}
inline void UseToolFont( QWidget* Row ) { UseToolFont( Row, [] {} ); }

// 제목: 굵게 16. 화면 글꼴이 바뀌면 따라간다.
inline QLabel* NewDetailTitle( QWidget* Parent )
{
    auto* Title = new QLabel( Parent );
    Title->setTextFormat( Qt::PlainText );
    Title->setWordWrap( true );
    Title->setTextInteractionFlags( Qt::TextSelectableByMouse );
    const auto Apply = [Title] { Title->setFont( fm::style::pixelFont( QApplication::font(), 16, QFont::Bold ) ); };
    Apply();
    QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Title, Apply );
    return Title;
}

// 제목 줄을 붙이고, 그 아래 내용이 들어갈 자리를 돌려준다. 내용은 제목보다 8 안쪽에서 시작한다.
inline QVBoxLayout* DetailBody( QVBoxLayout* Outer, QWidget* Title, QWidget* Parent )
{
    Outer->setContentsMargins( 0, 0, 0, 0 );
    Outer->setSpacing( 0 );
    auto* Row = DetailTitleRow( Title, Parent );
    Row->setContentsMargins( 16, 8, 12, 8 );
    Outer->addLayout( Row );
    auto* Body = new QVBoxLayout;
    Body->setContentsMargins( 24, 0, 24, 16 );
    Body->setSpacing( 8 );
    Outer->addLayout( Body, 1 );
    return Body;
}

// 상세 칸의 탭. 틀 없이 탭 아래에 줄 하나만 긋는다.
inline QTabWidget* NewDetailTabs( QWidget* Parent )
{
    auto* Tabs = new QTabWidget( Parent );
    Tabs->setDocumentMode( true );
    Tabs->tabBar()->setExpanding( false );
    Tabs->tabBar()->setDrawBase( true );
    Tabs->setUsesScrollButtons( true );
    return Tabs;
}

// 이름표 칸의 글자. 값보다 흐리게 그린다.
inline void StyleDetailName( QLabel* Name )
{
    const auto Apply = [Name] {
        auto Colors = Name->palette();
        Colors.setColor( QPalette::WindowText, fm::style::ThemeManager::instance().colors()[fm::style::Token::Fg2] );
        Name->setPalette( Colors );
    };
    Apply();
    QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Name, Apply );
}
inline QLabel* NewDetailName( const QString& Text, QWidget* Parent = nullptr )
{
    auto* Name = new QLabel( Text, Parent );
    Name->setTextFormat( Qt::PlainText );
    // 값이 여러 줄이면 이름은 첫 줄 옆에 둔다.
    Name->setAlignment( Qt::AlignRight | Qt::AlignTop );
    StyleDetailName( Name );
    return Name;
}

// 값. 경로와 명령줄은 빈칸이 없어 QLabel 이 줄을 바꾸지 못하고 칸을 옆으로 밀어냈다. 구분 기호 뒤와 긴 낱말 안에
// 너비 없는 빈칸을 넣어 줄을 바꾸고, 복사할 때는 그 빈칸을 뺀다.
class CDetailValue final : public QLabel
{
  public:
    static constexpr char16_t Break = 0x200B;
    explicit CDetailValue( const QString& Text, QWidget* Parent = nullptr ) : QLabel( Parent )
    {
        setTextFormat( Qt::PlainText );
        setWordWrap( true );
        setTextInteractionFlags( Qt::TextSelectableByMouse );
        setAlignment( Qt::AlignLeft | Qt::AlignTop );
        SetValue( Text );
    }
    void SetValue( const QString& Text )
    {
        QString Broken;
        Broken.reserve( Text.size() + 16 );
        int Run = 0;
        for( qsizetype Index = 0; Index < Text.size(); ++Index )
        {
            const auto Letter = Text[Index];
            Broken.append( Letter );
            Run = Letter.isSpace() ? 0 : Run + 1;
            // 대리 쌍과 결합 문자는 나누지 않는다.
            const bool Whole = !Letter.isHighSurrogate() && ( Index + 1 >= Text.size() || !Text[Index + 1].isMark() );
            if( Whole && ( QStringLiteral( "\\/_-,;=&?" ).contains( Letter ) || Run > 24 ) ) Broken.append( QChar( Break ) );
        }
        setText( Broken );
    }
    QString Value() const { return text().remove( QChar( Break ) ); }

  protected:
    void keyPressEvent( QKeyEvent* Event ) override
    {
        if( Event == QKeySequence::Copy ) { copy( selectedText() ); Event->accept(); return; }
        QLabel::keyPressEvent( Event );
    }
    void contextMenuEvent( QContextMenuEvent* Event ) override
    {
        fm::ui::Menu Menu( this );
        auto* Part = Menu.addAction( QCoreApplication::translate( "DetailParts", "복사" ), this, [this] { copy( selectedText() ); } );
        Part->setEnabled( hasSelectedText() );
        Menu.addAction( QCoreApplication::translate( "DetailParts", "값 전체 복사" ), this, [this] { copy( text() ); } );
        Menu.exec( Event->globalPos() );
        Event->accept();
    }

  private:
    static void copy( QString Text )
    {
        if( !Text.isEmpty() ) QApplication::clipboard()->setText( Text.remove( QChar( Break ) ) );
    }
};

// 이름표는 오른쪽, 값은 왼쪽에 맞춘 표.
inline QFormLayout* NewDetailForm( QWidget* Page = nullptr )
{
    auto* Form = Page ? new QFormLayout( Page ) : new QFormLayout;
    Form->setContentsMargins( 0, 0, 0, 0 );
    Form->setHorizontalSpacing( 16 );
    Form->setVerticalSpacing( 8 );
    Form->setLabelAlignment( Qt::AlignRight | Qt::AlignTop );
    Form->setFieldGrowthPolicy( QFormLayout::AllNonFixedFieldsGrow );
    return Form;
}
inline CDetailValue* AddDetailRow( QFormLayout* Form, const QString& Name, const QString& Value )
{
    auto* Field = new CDetailValue( Value.isEmpty() ? QStringLiteral( "—" ) : Value );
    Form->addRow( NewDetailName( Name ), Field );
    return Field;
}
inline void ClearDetailRows( QFormLayout* Form ) { while( Form->rowCount() ) Form->removeRow( 0 ); }
// 표를 통째로 바꾼다. 이름이 그대로면 값만 고쳐 골라 둔 글자와 스크롤 위치를 지킨다. 값이 빈 줄은 뺀다.
inline void SetDetailRows( QFormLayout* Form, const QVector<QPair<QString, QString>>& Rows )
{
    QVector<QPair<QString, QString>> Shown;
    for( const auto& Row : Rows ) if( !Row.second.isEmpty() ) Shown.append( Row );
    const auto Cell = [Form]( int Row, QFormLayout::ItemRole Role ) { return qobject_cast<QLabel*>( Form->itemAt( Row, Role )->widget() ); };
    bool Same = Form->rowCount() == Shown.size();
    for( int Index = 0; Same && Index < Shown.size(); ++Index ) Same = Cell( Index, QFormLayout::LabelRole )->text() == Shown[Index].first;
    if( !Same ) ClearDetailRows( Form );
    for( int Index = 0; Index < Shown.size(); ++Index )
    {
        if( !Same ) { AddDetailRow( Form, Shown[Index].first, Shown[Index].second ); continue; }
        auto* Field = static_cast<CDetailValue*>( Cell( Index, QFormLayout::FieldRole ) );
        if( Field->Value() != Shown[Index].second ) Field->SetValue( Shown[Index].second );
    }
}
// 글과 표를 위에서부터 놓는 탭 한 쪽.
inline QVBoxLayout* NewDetailPage( QWidget* Page )
{
    auto* Column = new QVBoxLayout( Page );
    Column->setContentsMargins( 0, 16, 0, 0 );
    Column->setSpacing( 16 );
    return Column;
}
inline QLabel* NewDetailText( QWidget* Parent )
{
    auto* Text = new QLabel( Parent );
    Text->setTextFormat( Qt::PlainText );
    Text->setWordWrap( true );
    Text->setAlignment( Qt::AlignTop | Qt::AlignLeft );
    Text->setTextInteractionFlags( Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard );
    return Text;
}

// 아래 단추 줄. AddDetailGap 뒤에 붙인 단추는 오른쪽 끝에 선다. 상세 칸은 384까지 좁아지므로 글을 자르지 않고
// 다음 줄로 넘긴다.
inline fm::ui::FlexLayout* NewDetailActions( QWidget* Bar )
{
    auto* Row = new fm::ui::FlexLayout( Bar );
    Row->setContentsMargins( 0, 0, 0, 0 );
    Row->setWrap( fm::ui::FlexLayout::Wrap::Wrap );
    Row->setGap( 8 );
    return Row;
}
inline fm::ui::Button* AddDetailButton( fm::ui::FlexLayout* Row, const QString& Name, const QString& Text, const QString& Key = {} )
{
    auto* Button = new fm::ui::Button( Text, Row->parentWidget() );
    Button->setObjectName( Name );
    if( !Key.isEmpty() ) Button->setKeyHint( Key );
    Row->addWidget( Button, 0, 0 );
    return Button;
}
inline void AddDetailGap( fm::ui::FlexLayout* Row )
{
    auto* Gap = new QWidget( Row->parentWidget() );
    Gap->setFixedHeight( 1 );
    Row->addWidget( Gap, 1, 1, 0 );
}

} // namespace hc::ui
