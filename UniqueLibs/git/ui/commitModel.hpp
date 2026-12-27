#pragma once

/// 모듈

/// UIs
#include "commitGraph.hpp"
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractTableModel>
#include <memory>

/// 커밋 목록. 이력 · 커밋 열기 창 · 파일 이력이 열만 달리해 함께 쓴다.
/// 처음 묶음이 오면 바로 보이고, 정한 수만큼 읽으면 멈춘다. 끝 가까이 스크롤하면 More() 가 이어 읽는다.
namespace hc::git::ui
{
    struct CommitRow
    {
        LogRow              log_;
        GraphRow            graph_;
        RepoPath            path_;                  // 파일 이력에서만: 이 커밋이 끝난 뒤의 경로, 지운 커밋이면 지우기 전의 경로. 저장소에 적힌 바이트 그대로다
        bool                pushed_ = false;        // 원격 브랜치에서 닿는 커밋. 모든 브랜치를 볼 때만 뜻이 있다
    };

    class CommitModel final : public QAbstractTableModel
    {
        Q_OBJECT
    public:
        enum class Column { Flow, Title, Author, Date, FullDate, Lines, Id };
        CommitModel( QList<Column> Columns, QObject* Parent );
        ~CommitModel() override;

        /// 새 질의. 지금 목록은 새 첫 묶음이 올 때까지 남긴다. Keep 이 있으면 그 커밋이 나올 때까지 읽은 뒤에 바꾸므로 고른 줄이 사라지지 않는다.
        /// 읽지 못하면 다른 질의의 목록은 비우고, 같은 질의의 목록은 남긴 채 Stale() 로 알린다.
        void                Load( std::shared_ptr<Repository> Repo, const LogQuery& Query, int Limit, const ObjectId& Keep = {} );
        /// 지금 보이는 목록이 이 질의의 답인지, 또 마지막으로 물은 것이 이 질의인지. 결과가 0건이어도 답이다.
        [[nodiscard]] bool  Shows( const Repository& Repo, const LogQuery& Query ) const;
        [[nodiscard]] bool  Asked( const Repository& Repo, const LogQuery& Query ) const;
        void                More();
        void                Clear();
        [[nodiscard]] const QString& Text() const { return query_.text_; }
        [[nodiscard]] bool  Loading() const { return loading_; }
        [[nodiscard]] bool  Complete() const { return complete_; }      // 뿌리까지 다 읽음
        [[nodiscard]] bool  Plain() const { return plain_; }            // 찾기 · 경로로 좁혀 흐름을 그리지 않음
        [[nodiscard]] bool  HasRemote() const { return hasRemote_; }
        [[nodiscard]] int   Count() const { return int( rows_.size() ); }
        [[nodiscard]] const CommitRow& At( int Row ) const { return rows_[ size_t( Row ) ]; }
        [[nodiscard]] int   Find( const ObjectId& Id ) const;
        [[nodiscard]] int   Lanes( int First ) const;                   // 앞쪽 줄들에 필요한 차선 수
        [[nodiscard]] const std::optional<storage::Error>& Failure() const { return failure_; }
        [[nodiscard]] bool  Stale() const { return stale_; }            // 다시 읽지 못해 앞서 읽은 목록을 보이는 중
        /// 이어 읽는 사이에 이력이 바뀌어 처음부터 다시 읽을 때 지킬 커밋. 화면이 지금 고른 것을 돌려준다.
        std::function<ObjectId()> chosen_;

        int                 rowCount( const QModelIndex& Parent = {} ) const override;
        int                 columnCount( const QModelIndex& Parent = {} ) const override;
        QVariant            data( const QModelIndex& Index, int Role = Qt::DisplayRole ) const override;
        QVariant            headerData( int Section, Qt::Orientation Direction, int Role = Qt::DisplayRole ) const override;
        [[nodiscard]] Column At( const QModelIndex& Index ) const { return columns_[ Index.column() ]; }
        [[nodiscard]] int   IndexOf( Column Value ) const { return int( columns_.indexOf( Value ) ); }

    signals:
        void                sigReplacing();         // 바로 뒤에 목록이 바뀐다. 읽는 동안 새로 고른 줄을 기억할 마지막 기회
        void                sigReplaced();          // 목록이 새 질의의 결과로 바뀜
        void                sigProgress();          // 줄이 늘었거나 읽기가 끝남. 실패도 여기로 온다

    private:
        struct Batch;
        struct Reader;
        void                start( int Skip, int Limit );
        void                take( const Batch& Value );
        void                replace();
        [[nodiscard]] Cell  cell( const CommitRow& Row, Column Which ) const;

        QList<Column>       columns_;
        std::vector<CommitRow> rows_, staged_;
        QHash<ObjectId, int> index_;                // 번호로 줄 찾기
        std::shared_ptr<Repository> repo_;
        LogQuery            query_;
        QString             shownRepo_;             // 보이는 목록이 어느 저장소의 어떤 질의였는지
        LogQuery            shown_;
        ObjectId            keep_;
        std::shared_ptr<Reader> reader_;            // 차선과 도달 여부의 상태. 이어 읽을 때 물려받는다
        QObject*            running_ = nullptr;     // 지금 읽기의 감시자
        std::stop_source    stop_;
        int                 limit_ = 0;
        bool                staging_ = false, loading_ = false, complete_ = false, plain_ = false, hasRemote_ = false, stale_ = false;
        std::optional<storage::Error> failure_;
    };

    /// 흐름 칸은 그림, 나머지는 공통 셀.
    class CommitDelegate final : public RowDelegate
    {
    public:
        CommitDelegate( RowList* List, const CommitModel* Model ) : RowDelegate( List ), model_( Model ) {}
        void                paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override;
        GraphLook           look_;
    private:
        const CommitModel*  model_;
    };

    /// 바뀐 파일 목록.
    class ChangeModel final : public QAbstractTableModel
    {
        Q_OBJECT
    public:
        using QAbstractTableModel::QAbstractTableModel;
        /// 빈 값은 아직 읽지 않은 것이다. 머리에 개수를 적지 않는다.
        void                Set( std::optional<QList<Change>> Changes );
        [[nodiscard]] int   Count() const { return int( changes_.size() ); }
        [[nodiscard]] const Change& At( int Row ) const { return changes_[ Row ]; }
        [[nodiscard]] int   Find( const RepoPath& Path ) const;
        int                 rowCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : Count(); }
        int                 columnCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : 3; }
        QVariant            data( const QModelIndex& Index, int Role = Qt::DisplayRole ) const override;
        QVariant            headerData( int Section, Qt::Orientation Direction, int Role = Qt::DisplayRole ) const override;
    private:
        QList<Change>       changes_;
        bool                known_ = false;
    };
    [[nodiscard]] QString ChangeText( ChangeKind Kind );
    [[nodiscard]] QString LinesText( LineStats Stats, int Added, int Removed );        // +3 −6, 바이너리, 세지 않음
    [[nodiscard]] RepoPath PathOf( const Change& Value );               // 바뀐 뒤의 경로, 삭제면 바뀌기 전 경로
}
