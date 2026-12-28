#pragma once

/// 모듈

/// UIs
#include "panelSet.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/ui/panelHead.hpp"
#include "UniqueLibs/workspace/ui/panelMove.hpp"
#include "UniqueLibs/workspace/ui/tabDropOverlay.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CSoloMode;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>

// 워크스페이스마다 한 개. 패널을 지정하지 않은 명령만 지금 활성인 패널에 적용한다.
class CPanelCommands final : public QObject
{
    Q_OBJECT
  public:
    using Preset = hc::workspace::PanelLayout::Preset;
    using Edge = hc::workspace::Edge;
    using Entry = hc::ui::workspace::Entry;
    using Route = hc::ui::workspace::TabRoute;
    using Plan = hc::ui::workspace::MovePlan;
    using Options = hc::ui::workspace::DestinationOptions;

    struct Hooks
    {
        QString workspace_;
        std::function<QList<Entry>()> entries_;
        std::function<QString( const QString& )> key_;
        std::function<QString()> newProblem_;
        // 실행 함수는 성공하면 빈 문자열, 실패하면 화면에 표시할 이유를 돌려준다.
        // transfer는 새 자리 생성과 마지막 탭 처리까지 함께 성공하거나 함께 취소해야 한다.
        std::function<QString( const Plan& )> transfer_;
        // 닫을 때 탭 모두 옮기기. 받은 쪽에서 원래 패널까지 없앤다. 대체 탭은 최근 목록에 넣지 않는다.
        std::function<QString( CmpPanel*, CmpPanel*, const QStringList& )> merge_;
        std::function<QString( CmpPanel* )> detach_;
        std::function<QString( CmpPanel*, int )> moveProblem_;
    };
    struct State
    {
        bool known_ = false, checked_ = false;
        QString problem_;
        bool Enabled() const { return known_ && problem_.isEmpty(); }
    };

    CPanelCommands( CPanelSet* Set, CSoloMode* Solo, Hooks Actions );
    void SetHooks( Hooks Actions );
    QString Workspace() const { return actions_.workspace_; }
    bool HasOtherWorkspaces() const { return actions_.entries_ && actions_.entries_().size() > 1; }
    State Query( const QString& Id, CmpPanel* Panel = nullptr ) const;
    bool Execute( const QString& Id, CmpPanel* Panel = nullptr );
    void Menu( CmpPanel* Panel, QPoint At, bool LayoutOnly = false );
    QString LayoutProblem( Preset Kind ) const;
    bool Arrange( Preset Kind );
    Options Destinations( CmpPanel* Panel, int Index ) const;
    hc::ui::workspace::CTabSendMenu* SendMenu( CmpPanel* Panel, int Index, QWidget* Parent );
    void Choose( CmpPanel* Panel, int Index, bool Follow = false );
    Plan Check( const Route& Request ) const;
    bool Send( const Route& Request );
    static Route FromDrop( const Options& Source, const QString& Tab, const QString& Workspace,
                           const hc::ui::workspace::TabDrop& Drop, bool Copy );

  signals:
    void changed();
    void transferred();
    void notice( const QString& Text );

  private:
    bool eventFilter( QObject* Object, QEvent* Event ) override;
    QString splitProblem( CmpPanel* Panel, Edge Where ) const;
    CmpPanel* find( const QString& Id ) const;
    CmpPanel* neighbor( const CmpPanel* Panel, Edge Where ) const;
    void attach( CmpPanel* Panel );
    void refresh();
    void blocked( CmpPanel* Panel, Edge Where, const QString& Why );
    int shells( CmpPanel* Panel ) const;
    QString mergeProblem( CmpPanel* Panel, CmpPanel* To ) const;
    bool closePanel( CmpPanel* Panel );
    QList<Entry> entries() const;
    bool result( const QString& Error );

    CPanelSet* set_;
    QPointer<CSoloMode> solo_;
    Hooks actions_;
    QHash<CmpPanel*, QPointer<hc::ui::workspace::CPanelHead>> heads_;
    QPointer<hc::ui::workspace::CSplitNotice> notice_;
};
