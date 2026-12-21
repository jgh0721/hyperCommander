#include "stdafx.h"
#include "settingsController.hpp"

/// 모듈
#include "backgroundController.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QSettings>

namespace hc::search
{
    const QList<CommandRow>& Commands()
    {
        static const QList<CommandRow> Rows{
            {"검색 창 열기","전역",{"global"}},
            {"결과 안에서 찾기","검색 창",{"refine"}},
            {"자동 완성 열기 · 최근 검색","검색어 칸",{"complete","recent"}},
            {"대소문자 · 단어 · 경로 · 정규식","검색 창",{"case","word","path","regex"}},
            {"이름 · 내용","검색 창",{"name","content"}},
            {"미리 보기 보이기 · 숨기기","검색 창",{"preview"}},
            {"선택 따라가기","미리 보기",{"follow"}},
            {"원본 위치 열기","결과 목록",{"location"}},
            {"다시 찾기 · 지금 검색 저장","검색 창",{"refresh","save"}}
        };
        return Rows;
    }

    SettingsResult SaveSettings(SearchSettings& Store, Preferences Draft)
    {
        // 창의 표시 상태와 서버 협상 결과는 설정 편집 중에도 바뀔 수 있다.
        Draft.pages_["layout"] = Store.Current().pages_["layout"];
        const auto Before = Store.Draft();
        Store.Draft() = std::move(Draft);
        if (Store.Apply()) return {};
        Store.Draft() = Before;
        return {SettingsResult::Save, "설정을 저장하지 못했습니다. 설정 파일 경로와 쓰기 권한을 확인하세요."};
    }

    SettingsResult BackgroundController::ApplySettings(Preferences Draft)
    {
        const auto General = Draft.pages_["general"].toObject();
        const bool Resident = General["resident"].toBool();
        const auto Next = Resident && General["globalEnabled"].toBool() && !locked_
            ? Draft.pages_["keys"].toObject()["global"].toString() : QString{};
        const auto Previous = bound_;
        // 새 등록을 먼저 시험한다. 실패 시 이전 키를 복구하고 기존 파일·트레이는 그대로 둔다.
        const auto RestoreKey = [&] {
            if (Next == Previous) return;
            if (!bound_.isEmpty()) keys_.Release();
            bound_.clear();
            updateKey();
        };
        if (Next != Previous) {
            if (!Previous.isEmpty()) keys_.Release();
            bound_.clear();
            if (!Next.isEmpty()) {
                const auto Error = keys_.Bind(Next);
                if (Error) {
                    RestoreKey();
                    return {SettingsResult::Hotkey,tray::Failure.arg(Next).arg(Error)};
                }
                bound_ = Next;
            }
        }
        std::function<void()> Undo;
        const bool Enable = Resident && General["logon"].toBool();
        const bool WasEnabled = resident_ && settings_.Current().pages_["general"].toObject()["logon"].toBool();
        if (Enable != WasEnabled || settings_.Runtime().logonFailed_) {
            quint32 Code = 0;
            bool Ok = false;
            if (login_.stage_) {
                Code = login_.stage_(Enable,Undo);
                Ok = Code == 0;
            } else {
                // 다른 설정 폴더의 등록 값도 보존한다. 적용 도중 타 프로세스가 바꾼 값은 덮지 않는다.
                QSettings Registry(login_.key_, QSettings::NativeFormat);
                Registry.setFallbacksEnabled(false);
                const auto Before = Registry.value(tray::App);
                Ok = login_.Sync(Enable);
                const auto After = Registry.value(tray::App);
                if (Before != After) Undo = [Path = login_.key_,Before,After] {
                    QSettings Restore(Path,QSettings::NativeFormat);
                    Restore.setFallbacksEnabled(false);
                    if (Restore.value(tray::App) != After) return;
                    if (Before.isValid()) Restore.setValue(tray::App,Before);
                    else Restore.remove(tray::App);
                    Restore.sync();
                };
            }
            if (!Ok) {
                if (Undo) Undo();
                RestoreKey();
                return {SettingsResult::Logon,Code ? tr("Windows 로그온 시작 설정을 변경하지 못했습니다(%1).").arg(Code)
                    : tr("Windows 로그온 시작 설정을 변경하지 못했습니다.")};
            }
        }
        const auto Result = SaveSettings(settings_,std::move(Draft));
        if (Result.error_ != SettingsResult::None) {
            if (Undo) Undo();
            RestoreKey();
            return Result;
        }
        resident_ = Resident;
        settings_.Runtime().logonFailed_ = false;
        settings_.Runtime().registered_ = !bound_.isEmpty();
        if (window_) window_->SetResident(Resident);
        if (!testNotify_) tray_.setVisible(Resident);
        updateKey();
        return {};
    }
}
