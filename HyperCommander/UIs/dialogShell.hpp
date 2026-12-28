#pragma once
#include "UniqueLibs/remote/pcDestination.hpp"
#include <QDialog>
#include <QIcon>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <optional>
#include <QJsonObject>
#include <QFutureWatcher>
#include <functional>
#include <stop_token>
class QAbstractButton;
class QTimer;
class QRadioButton;
class QScrollArea;
class QTabWidget;
class QPushButton;

class QVBoxLayout;
class QHBoxLayout;
class QLabel;
class QComboBox;
class QCheckBox;
class QLineEdit;
class QSpinBox;
namespace fm::ui { class Banner; class Button; class DialogHeader; class PathEdit; class FolderPlanView; }

namespace hc::ui {
class DialogMessage;
// Resolves against an explicit folder; never uses the process working directory.
QString ResolveNativeDestination(const QString& Input, const QString& BaseDirectory);

// Product-owned frame. Only presentation primitives come from Fm::widgets.
class DialogShell : public QDialog
{
public:
    explicit DialogShell(const QString& Title, QWidget* Parent = nullptr);
    QVBoxLayout* BodyLayout() const { return bodyLayout_; }
    fm::ui::Button* AcceptButton() const { return accept_; }
    fm::ui::Button* CancelButton() const { return cancel_; }
    void SetTitle(const QString& Text);
    void SetSummary(const QString& Text);
    // 머리의 그림을 메뉴 그림 키로 정한다(fmstyle/MenuIcons.h).
    void SetIconKey(const QString& Key);
    void SetMessage(const QString& Text, bool Error = false);
    void SetAcceptEnabled(bool Enabled);
    void SetInitialInput(QLineEdit* Input);
    void EnableCompactLayout(int Width = 720);
    void FitToContents();

protected:
    void accept() override;
    void showEvent(QShowEvent* Event) override;
    bool eventFilter(QObject* Watched, QEvent* Event) override;
    void ResetBody();
    QPushButton* AddBackgroundButton(const QString& ObjectName, std::function<void()> Submit);
    // Footer row (message, buttons) and a trailing slot in the header band beside the title.
    QHBoxLayout* FooterLayout() const;
    void AddHeaderWidget(QWidget* Widget);
    static void SetBackgroundShortcut(QAbstractButton* Button);

private:
    void orderFooterTabs();

    fm::ui::DialogHeader* header_ = nullptr;
    DialogMessage* message_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    fm::ui::Button* accept_ = nullptr;
    fm::ui::Button* cancel_ = nullptr;
    QPushButton* backgroundButton_ = nullptr;
    QPointer<QLineEdit> initialInput_;
    QScrollArea* bodyScroll_ = nullptr;
    QWidget* body_ = nullptr;
    QWidget* headerContainer_ = nullptr;
    QHBoxLayout* headerRow_ = nullptr;
    QWidget* footer_ = nullptr;
    bool compact_ = false;
};

// Context remains in the command adapter: this value cannot execute file operations.
struct FileDialogRequest
{
    QString title_;
    QString summary_;
    QString label_;
    QString initialValue_;
    bool localFolder_ = false;
};

class FileInputDialog final : public DialogShell
{
public:
    explicit FileInputDialog(const FileDialogRequest& Request, QWidget* Parent = nullptr);
    QString Input() const;
    static std::optional<QString> Prompt(const FileDialogRequest& Request, QWidget* Parent);

private:
    void validateInput();
    fm::ui::PathEdit* input_ = nullptr;
};
class ArchiveExtractDialog final : public DialogShell {
public:
    ArchiveExtractDialog(const QStringList& Names, const QString& Destination, bool InsideArchive, QWidget* Parent = nullptr, const QString& BaseDirectory = {}, const QString& Computer = {}, remote::panel::ResolvePc Resolve = {});
    remote::panel::PcDestination Target() const;
    QString Destination() const;
    QString Conflict() const;
    bool SeparateFolders() const;
    bool PreservePaths() const;
    QString IncludePattern() const;
    bool Background() const { return background_; }
private:
    void validate();
    QString baseDirectory_, computer_, summaryText_;
    remote::panel::ResolvePc resolve_;
    QLineEdit* destination_;
    QLineEdit* pattern_;
    QCheckBox *separate_, *paths_, *overwrite_;
    bool background_ = false;
};
// 파일 작업 대화상자의 선택 요약 줄 수. 아이콘은 이만큼만 모은다(전체 선택 수백만 행에서 아이콘을 읽지 않게).
inline constexpr int FileOperationSummaryRows = 3;
// Product request values are captured before entering the modal event loop.
class FileOperationDialog;
struct FileOperationDialogRequest
{
    QString command_;
    QString source_;
    QString initialValue_;
    QStringList names_;
    bool nativeDestination_ = false;
    bool manifestSelection_ = false;
    bool nativeSource_ = false;
    bool copyEngine_ = true;
    QString providerKey_;
    QString relativeBase_;
    // 평면 보기: 선택 항목이 기준 폴더 아래 하위 폴더에 있는 수. 0보다 크면 "폴더 구조 유지 · 한 폴더로 모으기"를 보인다.
    int flatFolders_ = 0;
    // names_ 앞쪽 FileOperationSummaryRows 개와 같은 순서: 파일 목록이 이미 그린 셸 아이콘과 폴더 여부
    // (선택 요약 줄에 그대로 그린다). 없으면 종류 그림. 위치 순 초기화를 쓰는 곳이 있어 맨 뒤에 둔다.
    QList<QIcon> icons_;
    QList<bool> directories_;
    // 원본과 대상이 모두 이 이름의 다른 PC에 있다. 그 PC가 혼자 실행한다.
    QString computer_;
    // 휴지통에서 꺼낼 때: names_ 는 꺼낸 뒤의 이름이고, 디스크의 실제 경로와 보여 줄 위치 · 안내는 따로 준다.
    QStringList paths_;
    QString sourceText_, note_;
    remote::panel::ResolvePc resolve_;
    // 대상 패널이 숨어 있거나 패널이 셋 이상일 때, 처음 들어 있는 경로가 어디인지 알리는 글.
    QString hiddenNote_;
    // 패널이 셋 이상일 때 대상이 아닌 패널의 폴더. 경로 칸의 기록 맨 앞에 둔다.
    QStringList panels_;
    QStringList sizes_;
    // 복사와 이동에서 패널이 셋 이상일 때만 대상 줄을 만든다.
    std::function<QWidget*(FileOperationDialog*)> targetPicker_;
    bool archiveTarget_ = false;
    bool CopyEngine() const { return copyEngine_ && !archiveTarget_; }
    bool CopyOption(int Index, bool Native, bool Peer) const
    {
        return Index < 4 && CopyEngine() && ((Native && (Index < 2 || nativeSource_)) || (Peer && Index < 2));
    }
};
class FileOperationDialog final : public DialogShell
{
public:
    explicit FileOperationDialog(const FileOperationDialogRequest& Request, QWidget* Parent = nullptr);
    QString Input() const;
    ~FileOperationDialog() override;
    using VerifyFolder = std::function<void(QWidget*, std::function<void(QString)>)>;
    void SelectPanel(const QString& Workspace, const QString& Panel, const QString& Path,
                     std::string Location, bool Remote, bool Archive, bool Peer, VerifyFolder Verify, std::function<void()> Clear);
    bool CopyEngine() const { return request_.CopyEngine(); }
    void BrowsePanel();
    QString TargetWorkspace() const { return targetWorkspace_; }
    QString TargetPanel() const { return targetPanel_; }
    const std::string& TargetLocation() const { return targetLocation_; }
    QString Conflict() const;
    QString ResolvedTarget() const;
    remote::panel::PcDestination Destination() const;
    bool TargetIsName() const;
    bool Background() const { return background_; }
    bool PreserveMetadata() const;
    bool VerifyCopy() const;
    bool CopyAcl() const;
    bool CopyStreams() const;
    QString IncludePattern() const;
    quint64 SpeedLimit() const;
    bool CreateParents() const;
    bool OpenCreatedFolder() const;
    bool KeepStructure() const;
    bool Recycle() const;
    bool AllowReadOnly() const;
    static QStringList RecentTargets(const QString& Provider);
    static bool RememberTarget(const QString& Provider, const QString& Target);
private:
    void accept() override;
    void validateInput(bool RefreshProbe = true);
    void setCopyOptions(bool Archive, bool Native, bool Peer);
    bool initialArchive_ = false;
    QString targetWorkspace_, targetPanel_;
    std::string targetLocation_;
    VerifyFolder verifyFolder_;
    std::function<void()> clearPanel_;
    bool remoteFolder_ = false, settingFolder_ = false, checkingFolder_ = false;
    quint64 folderRevision_ = 0;
    void probeTarget();
    void summarizeSource();
    void arrangeCompactOperation();
    void updateOptionSummary();
    void toggleAdvancedOptions();
    QCheckBox* metadata_ = nullptr;
    QCheckBox* verify_ = nullptr;
    QCheckBox* acl_ = nullptr;
    QCheckBox* streams_ = nullptr;
    QLineEdit* filter_ = nullptr;
    QSpinBox* speed_ = nullptr;
    bool background_ = false;
    FileOperationDialogRequest request_;
    QComboBox* targetMode_ = nullptr;
    QCheckBox* parents_ = nullptr;
    QRadioButton* keepStructure_ = nullptr;
    QCheckBox* openCreated_ = nullptr;
    QCheckBox* readonly_ = nullptr;
    QRadioButton* recycle_ = nullptr;
    QLabel* sourceSummary_ = nullptr;
    QLabel* targetSummary_ = nullptr;
    QTimer* probeTimer_ = nullptr;
    QFutureWatcher<QJsonObject>* targetWatcher_ = nullptr;
    std::stop_source stop_;
    quint64 generation_ = 0;
    QString inspectedTarget_;
    QString targetKind_;
    // 대상 드라이브가 없을 때(targetKind_ == "noDrive") 그 문자와 이 세션의 드라이브 목록 — 칸 아래 오류 문장(시안 er-05).
    QPair<QString, QString> driveProbe_;
    bool sourceDirectory_ = false;
    fm::ui::PathEdit* input_ = nullptr;
    fm::ui::FolderPlanView* plan_ = nullptr;
    QLabel* preview_ = nullptr;
    QComboBox* conflict_ = nullptr;
    QCheckBox* extension_ = nullptr;
    QWidget* advanced_ = nullptr;
    QTabWidget* advancedTabs_ = nullptr;
    QPushButton* advancedToggle_ = nullptr;
    QLabel* optionSummary_ = nullptr;
};
} // namespace hc::ui
