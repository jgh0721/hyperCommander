#pragma once

/// 모듈
#include "cmpPanel.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/ui/gitUi.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
namespace hc::operations { struct FileOperationRequest; }
class GitSession;
class CommandUiBridge;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <stop_token>

// 탭의 수명은 모델을 따르고, 명령의 대상(반대편)은 실행할 때 찾는다.
class GitPanel final : public QObject
{
    Q_DECLARE_TR_FUNCTIONS(GitPanel)
public:
    explicit GitPanel(CmpPanel* Panel);
    enum class CopyResult { Ready, Cancelled, Failed, Disabled };
#ifdef QT_TESTLIB_LIB
    std::function<CopyResult()> offerForTest_;
    // 오프스크린 시험에서는 비교 프로그램을 띄우지 않고 전달할 파일과 소유권을 검사한다.
    std::function<void(const QStringList&, std::shared_ptr<void>)> compareForTest_;
#endif
    static hc::git::ui::Page* Page(CViewT* View);
    void Bind(CViewT* View);
    QJsonObject Capture(hc::git::ui::Page* Page) const;
    void Restore(const QJsonObject& Saved);
    void Navigate(int Index, const QString& Address, bool Nearest = false, bool Following = false);
    void DirectoryChanged(CFSModel* Model, const hc::storage::Locator& Where);
    bool ApplyTitle(int Index);
    void Title(int Index, const hc::storage::Locator& Where);
    // 저장된 정보만으로 정하는 탭 이름. 열려 있는 탭이면 세션이 아는 이름을 먼저 쓴다.
    static QString PlaceTitle(const hc::workspace::TabState& Tab, const GitSession* Current = nullptr);
    void ApplyChrome();
    bool Sync();
    bool Header(const hc::storage::Locator& Where);
    bool Volume();
    bool Status();
    QString WorkingDirectory() const;
    bool TwoCommits() const;
    QString Note() const;
    void AddLocations(QMenu* Menu);
    bool Execute(const QString& Id, const QModelIndex& Index = {});
    bool Blocked(const QString& Id) const;
    void UpdateCommands(CommandUiBridge* Bridge);
    bool ContextMenu(QMenu* Menu, const QModelIndex& Index);
    void Switched();
    void Adopt(CFSModel* Model);
    // Command: 바로 뒤에 목록을 다시 읽으므로 비교는 그때 한 번만 새로 한다.
    enum class RefreshReason { Window, FileJob, Command };
    void Refresh(RefreshReason Reason = RefreshReason::Window);
    void ReadFailed(CFSModel* Model, bool Missing = false);
    static void Initialize();
    void FollowSelection();
    void ReloadSettings();
    static hc::git::Result<bool> ConfigureCopy(QWidget* Parent, hc::operations::FileOperationRequest& Request, const QString& Date = {},
        std::optional<bool> Filtered = {}, bool Gather = false, std::shared_ptr<hc::git::Repository> Opened = {});
    void SaveColumns(CFSModel* Model, CGridView* Grid) const;

private:
    CmpPanel* panel_;
    QWidget* band_;
    QLabel* summary_;
    QWidget* readOnly_;
    QPushButton *repository_, *branch_, *change_, *other_, *more_, *latest_, *keep_, *link_, *compare_, *move_;
    QTimer* probe_;
    QString candidatePath_;
    std::stop_source probeStop_;
    std::optional<hc::git::ui::OpenCommitChoice> opening_;
    bool linked_ = false;
    QPointer<CViewT> preview_;
    CmpPanel* other() const;
    CFSModel* model() const;
    GitSession* session() const;
    hc::git::ui::Page* page() const;
    void notice(const QString& Text) const;
    void probe(bool Clicked);
    void branchMenu();
    void moreMenu();
    void relocate();
    void open(const hc::git::ui::OpenCommitChoice& Choice);
    void history(const QString& Path, const QString& Repository = {}, const QByteArray& From = {}, const QByteArray& File = {}, const QJsonObject& Saved = {});
    void showDiff(const hc::git::ui::DiffRequest& Request);
    void compare(const hc::git::ui::DiffRequest& Request);
    void view(const QString& Repository, const QByteArray& Commit, const QByteArray& Path);
    void copy(const QString& Repository, const QByteArray& Commit, const QList<QByteArray>& Paths, bool Archive = false);
    void updatePeer();
    void updateBranch(GitSession* Session);
    void refreshColumns(GitSession* Session, bool Changed, bool Recheck = false);
    std::optional<hc::git::ui::DiffRequest> selected(const QModelIndex& Index) const;
};
