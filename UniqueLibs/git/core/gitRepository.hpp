#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitProcess.hpp"
#include "gitRegistry.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <memory>

/// 저장소 하나. 만든 뒤에는 바뀌지 않으며 여러 스레드가 함께 써도 된다. 모든 조회는 부르는 스레드를 막는다.
/// 읽기만 한다. HEAD, 브랜치, 스테이지, 작업 파일, 설정을 바꾸는 함수는 이 단계에 없다.
namespace hc::git
{
    /// 실행 없이 파일만 보고 찾은 저장소 후보. 경로 줄 단추처럼 자주 묻는 곳에서 쓴다.
    struct Candidate
    {
        QString             workTree_;              // bare 면 빈 값
        QString             gitDirectory_;
        bool                ownedByOther_ = false;  // 폴더 주인이 지금 사용자가 아님( 관리자 그룹 소유는 git의 규칙을 따른다 )
        bool                bare_ = false;
        QString             ownerName_;             // 다른 사용자일 때 표시할 이름
    };
    /// Path 와 그 위 폴더에서 .git 폴더 · 파일을 찾는다. 프로세스를 띄우지 않는다. 로컬 드라이브면 UI 스레드에서도 된다.
    [[nodiscard]] std::optional<Candidate> FindCandidate( const QString& Path, bool AllowRemote = false );
    /// HEAD 파일만 읽어 브랜치 이름이나 짧은 번호를 얻는다. 프로세스를 띄우지 않는다.
    struct HeadLabel { QString text_; bool detached_ = false; bool unborn_ = false; };
    [[nodiscard]] std::optional<HeadLabel> ReadHeadLabel( const Candidate& Candidate, bool AllowRemote = false );

    struct RepositoryInfo
    {
        QString             id_, name_;
        QString             workTree_, gitDirectory_, commonDirectory_;
        bool                bare_ = false, partial_ = false, shallow_ = false;
        int                 idLength_ = 40;
        Program             program_;
    };

    enum class CommitProblem { None, Empty, Ambiguous, SameNameRefs, NotFound, NotCommit };
    struct CommitChoice { QString label_; ObjectId commit_; QString subject_; QDateTime date_; std::optional<RefKind> ref_; };
    struct CommitLookup
    {
        CommitProblem       problem_ = CommitProblem::None;
        std::optional<Commit> commit_;
        QString             label_;                 // 브랜치 · 태그로 찾았으면 짧은 이름
        QByteArray          ref_;
        QList<CommitChoice> choices_;               // 하나로 정할 수 없을 때 고를 것, 또는 가장 비슷한 이름
    };

    struct LogQuery
    {
        ObjectId            from_;                  // 비어 있으면 allBranches_ 에 따라 모든 브랜치 또는 HEAD
        bool                allBranches_ = false;
        QString             text_;                  // 제목 · 작성자 · 커밋 번호 · 경로에서 찾기
        RepoPath            path_;                  // 이 경로를 바꾼 커밋만
        bool                follow_ = false;        // 파일 하나의 이력: 이름이 바뀌기 전까지 이어서 찾고 바뀐 줄 수를 센다
        ObjectId            contains_;               // 이 내용을 추가하거나 지운 커밋( --find-object )
        bool                addedOnly_ = false;     // contains_가 새 쪽에 있는 행만
    };
    /// 한 번에 온 줄들. false 를 돌려주면 그만 읽는다.
    using LogSink = std::function<bool( const QList<LogRow>& )>;

    /// 경로별 마지막 변경. 다 찾으면 끝난다. false 를 돌려주면 그만 찾는다.
    struct LastChange { RepoPath path_; ObjectId commit_; QDateTime date_; };
    using LastChangeSink = std::function<bool( const QList<LastChange>& )>;

    class FilterSession;

    class Repository final : public std::enable_shared_from_this<Repository>
    {
    public:
        /// 신뢰 확인 → 버전 확인 → rev-parse → 등록. 다른 사용자가 만든 저장소는 신뢰하기 전에는 실행하지 않고 code::Untrusted.
        [[nodiscard]] static Result<std::shared_ptr<Repository>> Open( const QString& Path, const QJsonObject& Settings, const OperationContext& Context );
        /// 등록 번호로 연다. 같은 저장소는 살아 있는 객체를 함께 쓴다.
        [[nodiscard]] static Result<std::shared_ptr<Repository>> OpenId( const QString& Id, const QJsonObject& Settings, const OperationContext& Context );
        ~Repository();

        [[nodiscard]] const RepositoryInfo& Info() const;

        [[nodiscard]] Result<CommitLookup>      Lookup( const QString& Input, const OperationContext& Context ) const;
        [[nodiscard]] Result<Commit>            Read( const ObjectId& Id, const OperationContext& Context ) const;
        /// 제목·날짜 등 요약을 입력 순서로 준다. 없는 커밋은 생략한다.
        [[nodiscard]] Result<QList<Commit>>     ReadMany( const QList<ObjectId>& Ids, const OperationContext& Context ) const;
        [[nodiscard]] Result<QList<Ref>>        Refs( const OperationContext& Context ) const;
        [[nodiscard]] Result<storage::Unit>     Log( const LogQuery& Query, const LogSink& Sink, const OperationContext& Context ) const;
        [[nodiscard]] Result<int>               CountFiles( const ObjectId& Commit, const OperationContext& Context ) const;

        /// 커밋이 부모에게서 바꾼 것. Parent 는 병합 커밋의 부모 순서, 첫 커밋은 빈 폴더와 비교한다. 바뀐 줄 수를 함께 센다.
        [[nodiscard]] Result<QList<Change>>     CommitChanges( const ObjectId& Commit, int Parent, const OperationContext& Context ) const;
        /// 커밋과 지금 작업 폴더. 추적하지 않는 파일 수는 Untracked 에. 크기는 채우고 줄 수는 세지 않는다.
        [[nodiscard]] Result<QList<Change>>     WorkChanges( const ObjectId& Commit, int* Untracked, const OperationContext& Context ) const;
        [[nodiscard]] Result<QList<Change>>     TreeChanges( const ObjectId& Old, const ObjectId& New, const OperationContext& Context ) const;

        /// 복사·압축 계획은 커밋의 하위 폴더를 한 번에 읽는다.
        [[nodiscard]] Result<storage::Unit>     PrepareTree( const ObjectId& Commit, const OperationContext& Context, const RepoPath& Folder = {} ) const;
        [[nodiscard]] Result<QList<TreeEntry>>  Tree( const ObjectId& Commit, const RepoPath& Folder, const OperationContext& Context ) const;
        [[nodiscard]] Result<TreeEntry>         Entry( const ObjectId& Commit, const RepoPath& Path, const OperationContext& Context ) const;
        [[nodiscard]] Result<storage::Unit>     LastChanges( const ObjectId& Commit, const RepoPath& Folder, bool Recursive, const LastChangeSink& Sink, const OperationContext& Context ) const;
        /// 원격의 웹 주소( https://github.com/… 형식을 아는 서비스만 ). 접속하지 않는다.
        [[nodiscard]] Result<QString>           WebAddress( const ObjectId& Commit, const RepoPath& Path, const OperationContext& Context ) const;

        /// 지정 한도나 자동 작업의 한도를 넘으면 본문을 읽지 않고 전체 크기와 truncated_만 준다.
        [[nodiscard]] Result<BlobHead>         ReadBlobHead( const ObjectId& Blob, qint64 Limit, const OperationContext& Context ) const;
        /// 내용 하나. 커밋에 저장된 바이트 그대로이며 필터를 거치지 않는다. 뒤로 돌아가 읽을 수 있어야 한다.
        [[nodiscard]] Result<std::shared_ptr<storage::IReadStream>> OpenBlob( const ObjectId& Blob, const OperationContext& Context ) const;
        /// 작업 폴더에 꺼낼 때처럼 줄 끝과 .gitattributes 필터를 적용한 내용. 사용자가 고른 복사에서만 쓴다( LFS 는 내려받을 수 있다 ).
        [[nodiscard]] Result<std::shared_ptr<storage::IReadStream>> OpenFiltered( const ObjectId& Commit, const RepoPath& Path, const OperationContext& Context, FilterSession* Session = nullptr ) const;

    private:
        Repository();
        struct State;
        std::unique_ptr<State> state_;
    };
}
