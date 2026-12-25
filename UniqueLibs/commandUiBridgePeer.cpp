#include "stdafx.h"
#include "commandUiBridge.hpp"

/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/dialogShell.hpp"
/// 고유 라이브러리
#include "builtInFsModel.hpp"
#include "errorPresentation.hpp"
#include "fileJobUi.hpp"
#include "qtMessageDialog.hpp"
#include "remote/panelLocation.hpp"
#include "remote/peerCommands.hpp"

/// UI 구성요소
#include "UIs/Components/cmpView.hpp"

using namespace hc::storage;

namespace {
// 그 패널이 지금 보고 있는 다른 PC의 폴더.
std::optional<Locator> PeerFolder(CmpPanel* Panel)
{
    const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
    const auto Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    if (!Model || !Model->GetRoot() || Model->IsSearchResults()) return {};
    const auto At = Model->WorkspaceLocation();
    return At.kind_ == LocatorKind::Plugin && hc::remote::panel::IsPeer(At) ? std::optional(At) : std::nullopt;
}
}

// 다른 PC의 압축 파일을 그 PC에서 푼다. 창은 내 PC의 압축 해제 창을 그대로 쓴다.
void CommandUiBridge::extractOnPeer(const CommandContext& Context, std::vector<hc::operations::OperationSource> Sources, const QStringList& Names)
{
    namespace R = hc::remote::panel;
    const auto Pc = R::Id(Context.location_); const auto Name = R::PcLabel(Pc);
    const bool Inside = Context.location_.kind_ == LocatorKind::Archive;
    const auto Base = R::FolderOnPc(Context.location_); auto Folder = Base;
    // 반대 패널이 같은 PC를 보고 있으면 그 폴더에 푼다.
    for (auto* Other : main_->findChildren<CmpPanel*>())
        if (const auto At = Other != activePanel_ ? PeerFolder(Other) : std::nullopt; At && R::Id(*At) == Pc) Folder = R::FolderOnPc(*At);
    const bool Root = Inside && !Context.selectionManifest_ && Sources.size() == 1 && Sources.front().entry_.hints_.contains("virtualArchiveRoot");
    hc::ui::ArchiveExtractDialog Dialog(Names, Folder, Inside && !Root, main_, Base, Name);
    if (Dialog.exec() != QDialog::Accepted) return;
    const auto Target = R::OnPc(Pc, Dialog.Destination());
    if (!Target) { hc::ui::MessageDialog::information(main_, tr("파일 압축 해제"), tr("%1의 폴더를 D:\\폴더처럼 입력하세요.").arg(Name)); return; }
    std::vector<EntrySnapshot> Entries;
    for (auto& Source : Sources) Entries.push_back(std::move(Source.entry_));
    if (Root) {
        // 압축 파일의 맨 위 항목은 압축 파일 전체를 뜻한다.
        auto& At = Entries.front().locator_; At.nesting_.clear(); At.kind_ = LocatorKind::Plugin; Entries.front().hints_.erase("peerExpected");
    }
    auto Work = R::ExtractWork(Context.location_, std::move(Entries), Context.selectionManifest_,
        {*Target, Dialog.Conflict(), Dialog.IncludePattern(), Dialog.SeparateFolders(), Dialog.PreservePaths()});
    Work.foreground_ = !Dialog.Background();
    submitOnPeer(std::move(Work), Context, tr("파일 압축 해제"), {*Target, hc::remote::Parent(*Target).value_or(*Target)});
}

void CommandUiBridge::submitOnPeer(hc::remote::panel::PeerWork Work, const CommandContext& Context, const QString& Title, std::vector<Locator> Affected)
{
    auto Submitted = fileJobs_->Submit(std::move(Work));
    if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(main_, Title, hc::ui::ErrorText(Submitted.Failure())); return; }
    affectedLocations_[Submitted.Value().id_] = std::move(Affected);
    rememberJobSelection(Submitted.Value().id_, Context);
}
