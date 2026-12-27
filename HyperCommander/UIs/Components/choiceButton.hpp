#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QActionGroup>
#include <QKeyEvent>

#include <functional>

namespace hc::ui {

// 도구 줄에서 몇 가지 중 하나를 고르는 작은 단추( '1초 ▾', '64비트 보기 ▾' ). 콤보 상자는 입력 칸처럼 그려져
// 옆의 단추들과 모양이 어긋났다. 콤보 상자와 같은 이름의 함수를 두어 부르는 쪽은 그대로다.
class CChoiceButton final : public fm::ui::Button
{
  public:
    explicit CChoiceButton( QWidget* Parent ) : fm::ui::Button( Parent ), group_( new QActionGroup( this ) )
    {
        setCompact( true );
        auto* Items = new fm::ui::Menu( this );
        setMenu( Items );
        QObject::connect( group_, &QActionGroup::triggered, this, [this]( QAction* Item ) { setCurrentIndex( int( group_->actions().indexOf( Item ) ) ); } );
    }

    // 고른 항목이 바뀌면 부른다. QSignalBlocker 로 막은 동안에는 부르지 않는다.
    std::function<void( int )> changed_;

    void addItem( const QString& Text, const QVariant& Data )
    {
        auto* Item = menu()->addAction( Text );
        Item->setData( Data );
        Item->setCheckable( true );
        group_->addAction( Item );
        if( current_ < 0 ) setCurrentIndex( 0 );
    }
    int      count() const { return int( group_->actions().size() ); }
    int      currentIndex() const { return current_; }
    QString  currentText() const { return current_ < 0 ? QString{} : group_->actions().at( current_ )->text(); }
    QVariant currentData() const { return current_ < 0 ? QVariant{} : group_->actions().at( current_ )->data(); }
    int      findData( const QVariant& Data ) const
    {
        for( int Index = 0; Index < count(); ++Index )
            if( group_->actions().at( Index )->data() == Data ) return Index;
        return -1;
    }
    void setCurrentIndex( int Index )
    {
        if( Index < 0 || Index >= count() || Index == current_ ) return;
        current_ = Index;
        group_->actions().at( Index )->setChecked( true );
        setText( currentText() );
        if( changed_ && !signalsBlocked() ) changed_( Index );
    }

  protected:
    // 콤보 상자처럼 위·아래 키로도 바꾼다.
    void keyPressEvent( QKeyEvent* Event ) override
    {
        const int Step = Event->key() == Qt::Key_Down ? 1 : Event->key() == Qt::Key_Up ? -1 : 0;
        if( !Step || Event->modifiers() != Qt::NoModifier ) { fm::ui::Button::keyPressEvent( Event ); return; }
        setCurrentIndex( current_ + Step );
        Event->accept();
    }

  private:
    QActionGroup* group_;
    int           current_ = -1;
};

} // namespace hc::ui
