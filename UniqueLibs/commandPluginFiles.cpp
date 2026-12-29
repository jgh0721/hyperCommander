#include "stdafx.h"
#include "commandUiBridge.hpp"

/// UIs
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/unixModeDialog.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include "UniqueLibs/storageProviders.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/write.hpp"
#include "commonLibs/storage/materializedContent.hpp"

// 서버(SFTP)와 파일 시스템 플러그인의 파일에 쓰는 명령: 권한, 원래 파일로 열기.

using namespace hc::storage;

bool CommandUiBridge::promptPermissions(const Locator& Where, const std::vector<EntrySnapshot>& Entries)
{
    namespace Remote = hc::remote::panel;
    if (Entries.empty()) {
        hc::ui::MessageDialog::information(mainWidget(), tr("속성 변경"), tr("변경할 파일이나 폴더를 선택하세요."));
        return false;
    }
    const bool Plugin = hc::wfx::IsWfx(Where);
    QList<hc::ui::UnixModeDialog::Target> Targets;
    bool Links = false;
    for (const auto& Entry : Entries) {
        hc::ui::UnixModeDialog::Target Item{hc::wfx::PlainText(QString::fromStdString(Entry.name_)), Entry, {}};
        const auto Mode = Entry.hints_.find(Plugin ? "unixMode" : "posix.mode");
        bool Number = false;
        if (Mode != Entry.hints_.end()) {
            const auto Value = QString::fromStdString(Mode->second).toUInt(&Number);
            if (Number) Item.mode_ = Value & 07777;
        }
        // 링크에 적용하면 가리키는 파일의 권한이 바뀐다.
        Links |= Entry.hints_.contains("linkTarget");
        Targets.append(std::move(Item));
    }
    hc::ui::UnixModeDialog::Setter Apply;
    QString Reason, Place;
    if (Plugin) {
        const auto Root = QString::fromStdString(Where.root_);
        const auto At = hc::wfx::Mounts::Shared().Find(Root);
        Place = hc::wfx::DisplayPath(Root);
        if (!At) Reason = tr("플러그인이 끝났습니다. 탭을 다시 여세요.");
        else if (!At->Has("FsExecuteFile")) Reason = tr("이 플러그인은 권한 변경을 지원하지 않습니다.");
        else Apply = [At](const EntrySnapshot& Entry, quint32 Mode, std::stop_token Stop) {
            OperationContext Context;
            Context.stopToken_ = Stop;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            const auto Reply = At->Execute(hc::wfx::RemotePath(QString::fromStdString(Entry.locator_.root_)),
                QString("chmod %1").arg(Mode, Mode & 07000 ? 4 : 3, 8, QLatin1Char('0')), Context);
            if (!Reply.HasValue()) return hc::wfx::Explain(Reply.Failure());
            return Reply.Value().code_ == 0 ? QString() : tr("이 플러그인은 권한 변경을 지원하지 않습니다.");
        };
    } else {
        const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
        const auto Key = Remote::Id(Where);
        const auto Profile = Remote::Profile(Profiles, Key);
        Place = Remote::Label(Where, Profiles);
        const hc::remote::Endpoint Server{Remote::Sessions::Shared().client_, Key, 0, Remote::Charset(Profile)};
        if (Links) Reason = tr("링크의 권한은 바꿀 수 없습니다.");
        else if (!Server.client_) Reason = tr("서버에 연결되어 있지 않습니다.");
        else Apply = [Server](const EntrySnapshot& Entry, quint32 Mode, std::stop_token Stop) {
            OperationContext Context;
            Context.stopToken_ = Stop;
            const auto Reply = hc::remote::SetPermissions(Server, Entry, Mode, Context);
            if (Reply.HasValue()) return QString();
            return Reply.Failure().category_ == ErrorCategory::AccessDenied ? tr("파일의 소유자만 권한을 바꿀 수 있습니다.") : hc::ui::ErrorText(Reply.Failure());
        };
    }
    hc::ui::UnixModeDialog Dialog(std::move(Targets), Place, std::move(Apply), Reason, mainWidget());
    Dialog.exec();
    return Dialog.Changed();
}

// 로컬 파일을 모아 보이는 플러그인: 보기와 편집은 원래 파일로 한다. 그래야 저장이 원래 파일에 남는다.
bool CommandUiBridge::openLinkedFiles(const QString& Id, const std::vector<EntrySnapshot>& Entries)
{
    if (Entries.empty() || Entries.size() > 16) return false;
    const auto At = hc::wfx::Mounts::Shared().Find(Entries.front().locator_);
    if (!At || !At->Info()->local_) return false;
    struct Found { QList<std::pair<std::shared_ptr<IStorageProvider>, EntrySnapshot>> files_; QString error_; };
    QStringList Paths;
    for (const auto& Entry : Entries) {
        if (Entry.directory_) return false;
        Paths.append(hc::wfx::RemotePath(QString::fromStdString(Entry.locator_.root_)));
    }
    hc::wfx::Later(this, [At, Paths] {
        Found Result;
        for (const auto& Path : Paths) {
            OperationContext Context;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            const auto Local = At->LocalPath(Path, Context);
            if (!Local.HasValue()) { Result.error_ = hc::wfx::Explain(Local.Failure()); break; }
            const auto Kind = Local.Value().startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
            const auto Reader = MakeNativeReadProvider(Kind);
            const auto Entry = Reader->Resolve({Kind, Local.Value().toStdString()}, Context).get();
            if (!Entry.HasValue()) { Result.error_ = QString::fromStdString(Entry.Failure().code_); break; }
            Result.files_.append({Reader, Entry.Value()});
        }
        return Result;
    }, [this, Id, Origin = CaptureOrigin()](const Found& Result) {
        CommandScope Scope(*this, Origin);
        if (!Origin.window_ || !Origin.window_->Main()) return;
        if (!Result.error_.isEmpty()) { statusMessage(tr("문서를 열 수 없습니다: %1").arg(Result.error_), 8000); return; }
        hc::document::DocumentOpenRequest Request;
        Request.intent_ = Id == "hc.file.edit" ? hc::document::DocumentIntent::Edit : hc::document::DocumentIntent::View;
        for (const auto& [Reader, Entry] : Result.files_)
            Request.documents_.push_back({std::make_shared<ProviderContentSource>(Reader, Entry), MakeNativeWritableStorage(Entry.locator_.kind_, Reader)});
        Request.stillCurrent_ = [Guard = QPointer<CommandUiBridge>(this), Origin] {
            return Guard && Origin.window_ && Origin.window_->Main();
        };
        const auto Token = documents_->Capture(std::move(Request));
        documentOrigins_.insert(Token, Origin);
        if (!documents_->Open(Token)) documentOrigins_.remove(Token);
    });
    return true;
}
