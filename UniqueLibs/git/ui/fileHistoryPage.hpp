#pragma once

/// 모듈

/// UIs
#include "commitModel.hpp"
#include "pageBase.hpp"

#include "selection.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

class QSplitter;

/// 파일 하나의 이력( 시안 FileHistory ). 위는 그 파일을 바꾼 커밋, 아래는 고른 버전과 바로 앞 버전의 차이.
namespace hc::git::ui
{
    class FileHistoryPage final : public PageBase
    {
        Q_OBJECT
    public:
        FileHistoryPage( const QString& Repository, const ObjectId& From, const RepoPath& Path, QWidget* Parent );
        QString             Title() const override;
        QString             ToolTip() const override;
        QString             StatusLeft() const override;
        QString             StatusRight() const override;
        QJsonObject         CaptureState() const override;
        void                RestoreState( const QJsonObject& State ) override;
        bool                CanExecute( const QString& Command ) const override;
        bool                Execute( const QString& Command ) override;
        std::optional<DiffRequest> CurrentDiff() const override;
    protected:
        void                opened() override;
        void                reload() override;
        void                leave() override;
        bool                reading() const override;
        QWidget*            bodyFocus() const override;
        void                showEvent( QShowEvent* Event ) override;
    private:
        void                build();
        void                query( const ObjectId& Keep, bool Expect );
        void                replaced();
        void                progressed();
        void                place( int Row );
        void                refreshList();
        void                ask();
        void                refreshDetail();
        void                refreshPlate();
        void                fitList();
        void                showDiff();
        void                openFolder( bool NewTab );
        void                menu( const QPoint& At );
        [[nodiscard]] const CommitRow* version() const;
        [[nodiscard]] ObjectId wanted() const;      // 다시 읽거나 저장할 때 지킬 커밋. HistoryPage 와 같다
        /// 이 커밋이 바꾸기 전의 파일. 다음 줄이 아니라 실제 부모와 그때의 경로다. 갈라진 이력에서 다음 줄은 다른 브랜치의 버전일 수 있다.
        [[nodiscard]] DiffSide before() const;
        [[nodiscard]] DiffSide after() const;       // 이 커밋이 바꾼 뒤의 파일. 지웠으면 None
        [[nodiscard]] DiffSide content() const;     // 보거나 복사할 실제 내용. 지운 커밋이면 지우기 전의 것

        /// 지금 고른 버전과 그 앞의 차이. 명령은 늦추는 사이에도 이것을 쓴다.
        [[nodiscard]] std::optional<DiffRequest> diff() const;

        /// 아래 차이가 답하고 있는 비교. 한 커밋이 두 파일을 함께 바꾸고 갈래마다 다른 쪽을 이 이름으로 옮겼으면, 커밋 번호가 같아도 경로가 다르다.
        /// 앞 버전의 번호는 부모 계통에서 따로 찾아 안내에만 쓰므로 여기에 넣지 않는다.
        struct Asked { QString repository_; ObjectId commit_, previousCommit_; RepoPath path_, previousPath_; ChangeKind kind_; bool operator==( const Asked& ) const = default; };
        Answer<Asked, ObjectId> answer_;
        StaleStrip*         strip_ = nullptr;
        ObjectId            from_, keep_;
        int                 row_ = 0;
        bool                placing_ = false, moved_ = false, expect_ = false, lost_ = false, seeking_ = false;       // 뜻은 HistoryPage 와 같다
        RepoPath            file_;
        NamePlate*          plate_ = nullptr;
        fm::ui::Button      *currentButton_ = nullptr, *copyButton_ = nullptr, *openButton_ = nullptr;
        QStackedWidget*     listStack_ = nullptr;
        Notice*             empty_ = nullptr;
        QSplitter*          split_ = nullptr;
        RowList*            list_ = nullptr;
        CommitModel*        model_ = nullptr;
        fm::ui::Label       *id_ = nullptr, *note_ = nullptr;
        DiffView*           diff_ = nullptr;
        Latest*             folderWork_;
        QTimer              pickDelay_;
        QList<int>          sizes_;
        bool                fitted_ = false;        // 목록 높이를 한 번 맞췄거나 저장한 자리를 썼다
    };
}
