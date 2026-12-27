#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

/// Git 지원의 공통 값. 창과 화면은 이 값만 쓰고 git을 직접 실행하지 않는다.
/// 실패는 storage::Error 로 돌려준다. code_ 는 아래 이름만 쓰고, 화면 문구는 gitErrorText 가 한 곳에서 정한다.
namespace hc::git
{
    using storage::OperationContext;
    template<class T> using Result = storage::Result<T>;

    /// 소문자 16진수 전체 번호. SHA-1(40자)과 SHA-256(64자) 저장소가 있으므로 길이를 가정하지 않는다.
    using ObjectId = QByteArray;
    /// 저장소에 기록된 경로 그대로의 바이트. 구분자는 '/', 앞뒤에 '/'가 없다. 맨 위 폴더는 빈 값.
    using RepoPath = QByteArray;

    namespace code
    {
        inline constexpr const char* ProgramMissing    = "git.program-missing";     // git.exe 없음
        inline constexpr const char* ProgramOld        = "git.program-old";         // 필요한 버전보다 오래됨( nativePath_ = 그 파일 )
        inline constexpr const char* Untrusted         = "git.untrusted";           // 다른 사용자가 만든 저장소. 확인 전에는 실행하지 않음
        inline constexpr const char* NotRepository     = "git.not-repository";
        inline constexpr const char* RepositoryMissing = "git.repository-missing";  // 등록된 저장소가 그 자리에 없음
        inline constexpr const char* CommitMissing     = "git.commit-missing";
        inline constexpr const char* PathMissing       = "git.path-missing";        // 그 커밋에 없는 경로
        inline constexpr const char* ObjectMissing     = "git.object-missing";      // 부분 복제라서 내용이 이 PC에 없음
        inline constexpr const char* LfsPointer        = "git.lfs-pointer";         // 커밋에는 LFS 주소만 있음
        inline constexpr const char* LfsMissing        = "git.lfs-missing";         // git-lfs 없음
        inline constexpr const char* Submodule         = "git.submodule";           // 다른 저장소를 가리키는 항목이라 내용이 없음
        inline constexpr const char* Locked            = "git.locked";
        inline constexpr const char* TimedOut          = "git.timed-out";
        inline constexpr const char* Failed            = "git.failed";              // 그 밖의 실패( userAction_ 에 git의 마지막 오류 줄 )
    }

    struct Commit
    {
        ObjectId            id_;
        QList<ObjectId>     parents_;
        QString             author_, authorMail_, committer_, committerMail_;
        QDateTime           authored_, committed_;          // UTC
        QString             subject_, body_;
    };

    enum class RefKind { Branch, RemoteBranch, Tag, Head };
    struct Ref
    {
        RefKind             kind_ = RefKind::Branch;
        QString             name_;          // 짧은 이름: main, origin/main, v1.4.0
        QByteArray          full_;          // refs/heads/main
        ObjectId            target_;        // 가리키는 커밋( 주석 태그는 벗긴 결과 )
        QDateTime           date_;          // 그 커밋의 작성 시각
        QString             subject_;
        bool                current_ = false;
    };

    enum class ChangeKind { Added, Deleted, Modified, Renamed, TypeChanged, Unmerged };
    enum class LineStats { Unknown, Text, Binary };
    struct BlobHead
    {
        qint64 size_ = -1;
        QByteArray bytes_;                          // 한도를 넘으면 본문을 요청하지 않는다
        bool truncated_ = false;
    };
    struct LogRow
    {
        Commit              commit_;        // body_ 는 비어 있다
        QList<Ref>          refs_;
        QString             renamedFrom_;   // 파일 이력에서만: 이 커밋이 바꾸기 전 경로
        int                 added_ = -1, removed_ = -1;     // 파일 이력에서만. 바이너리는 -1
        ChangeKind          kind_ = ChangeKind::Modified;    // 파일 이력에서만
        RepoPath            oldPath_, newPath_;             // 이전·이후 경로 원본. 추가는 이전, 삭제는 이후가 비어 있다
        ObjectId            previousCommit_;                // 비교할 실제 부모. 추가는 빈 값
        RepoPath            previousPath_;                  // 그 부모에서 읽을 경로
        LineStats           stats_ = LineStats::Unknown;
    };

    struct Change
    {
        ChangeKind          kind_ = ChangeKind::Modified;
        RepoPath            oldPath_, newPath_;             // 추가는 oldPath_, 삭제는 newPath_ 가 비어 있다
        ObjectId            oldId_, newId_;                 // 작업 폴더 쪽은 비어 있을 수 있다
        quint32             oldMode_ = 0, newMode_ = 0;
        qint64              oldSize_ = -1, newSize_ = -1;   // 모르면 -1
        int                 added_ = -1, removed_ = -1;     // 바이너리이거나 묻지 않았으면 -1
        LineStats           stats_ = LineStats::Unknown;
        bool                comparisonUnavailable_ = false; // 작업 폴더의 필터 적용 결과를 비교할 수 없음
        bool                noLongerTracked_ = false;       // 삭제 줄이지만 같은 이름의 파일이 작업 폴더에 남음
    };

    enum class TreeKind { File, Executable, Link, Folder, Submodule };
    struct TreeEntry
    {
        TreeKind            kind_ = TreeKind::File;
        QByteArray          name_;
        ObjectId            id_;
        qint64              size_ = -1;                     // 부분 복제에서 받지 않은 내용은 -1
    };

    /// 표시용 이름. UTF-8이 아니면 잃는 글자 없이 %XX로 적는다.
    [[nodiscard]] bool IsLfsPointer( const QByteArray& Bytes );
    [[nodiscard]] QString DisplayPath( const RepoPath& Path );
    [[nodiscard]] QString ShortId( const ObjectId& Id );        // 앞 7자. 겹치는지는 확인하지 않는다
}
