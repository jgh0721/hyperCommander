#pragma once
// 메뉴 아이콘 키(시안 12차, 12-19 사용자 결정 7) — 명령 id · 기본 메뉴의 하위 메뉴 · 구역 머리 → 메뉴 단색 그림 키.
// 키와 그림은 waterColorStyle fmstyle/MenuIcons.h(시안 생성기 menu_icons.py 의 사전 I)와 같다. 대응은 시안 조각
// (hc-02 ~ hc-08 · hc-m-* · hc-x-settings-button)과 menu_icons.py 의 RULES(메뉴 글자 → 키)를 명령 id 로 옮긴 것이다.
// 시안에서 그림이 없는 항목(체크 · 라디오 · 자료 항목)은 표에 넣지 않는다.
//
// 주 메뉴 · 설정 단추 메뉴처럼 명령 액션을 보여 주는 메뉴는 액션 아이콘을 바꾸지 않고 동적 속성
// fm.menuIcon 만 붙인다 — fm::ui::Menu 가 메뉴에서만 그 그림을 쓰고, 도구 막대의 색 그림(commandUiBridge)은 그대로다.

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAction>
#include <QHash>
#include <QString>

namespace hc::ui
{
    /// 명령 id 의 메뉴 아이콘 키. 표에 없으면 빈 문자열.
    inline QString MenuIconKey( const QString& CommandId )
    {
        static const QHash<QString, QString> Keys{
            // 파일(hc-02 · hc-m-01-15)
            {"hc.viewer.open", "view"}, {"hc.file.edit", "edit"}, {"hc.file.compare", "compare"}, {"hc.file.copy", "copy"},
            {"hc.file.move", "move"}, {"hc.file.rename", "rename"}, {"hc.file.mkdir", "newfolder"}, {"hc.file.mklink", "link"},
            {"hc.file.new", "newfile"}, {"hc.file.delete", "delete"}, {"hc.file.batchRename", "multirename"},
            {"hc.file.permissions", "shieldok"}, {"hc.archive.create", "compress"}, {"hc.archive.extract", "extract"},
            {"hc.iso.create", "isonew"}, {"hc.iso.inspect", "isoinspect"}, {"hc.media.convertSelection", "convert"},
            {"hc.jobs.show", "gauge"}, {"hc.app.exit", "power"},
            // 선택(hc-03)
            {"hc.selection.select", "selplus"}, {"hc.selection.deselect", "selminus"}, {"hc.selection.all", "selectall"},
            {"hc.selection.clear", "selnone"}, {"hc.selection.invertAll", "selinvert"}, {"hc.selection.sameExtension", "selext"},
            {"hc.selection.clearExtension", "unselext"}, {"hc.selection.restore", "history"}, {"hc.selection.remember", "bookmark"},
            {"hc.selection.recall", "bookmarkin"}, {"hc.selection.invert", "togglenext"},
            // 보기(hc-m-04)
            {"hc.viewer.quick", "previewother"}, {"hc.viewer.close", "previewclose"}, {"hc.viewer.followSelection", "locate"}, {"hc.view.hidden", "viewoff"},
            {"hc.view.flat.toggle", "flat"},
            {"hc.panel.toggleSolo", "solo"}, {"hc.panel.soloLeft", "solo"}, {"hc.panel.soloRight", "solo"},
            {"hc.panel.showBoth", "twopanel"}, {"hc.viewer.fullscreen", "fullscreen"}, {"hc.panel.swapPosition", "swap"},
            // 명령(hc-04)
            {"hc.navigate.back", "back"}, {"hc.navigate.forward", "forward"}, {"hc.search.focus", "find"},
            {"hc.search.everything", "findindex"}, {"hc.search.window", "searchwindow"},
            {"hc.search.openLocation", "folderout"}, {"hc.navigate.path", "path"},
            {"hc.navigate.parent", "parent"}, {"hc.navigate.refresh", "refresh"}, {"hc.navigate.cancel", "stop"},
            {"hc.navigate.favorites", "star"}, {"hc.search.show", "findrange"}, {"hc.navigate.compatibility", "plug"},
            {"hc.navigate.enterFile", "enter"},
            {"hc.git.history", "clock"}, {"hc.git.fileHistory", "clock"}, {"hc.git.openCommit", "commit"}, {"hc.git.parentCommit", "commit"},
            {"hc.git.linkPanels", "chain"}, {"hc.git.commitFiles", "flat"}, {"hc.git.archiveCommit", "archive"}, {"hc.git.settings", "gear"},
            // 탭(hc-m-06)
            {"hc.tab.new", "tabnew"}, {"hc.tab.close", "tabclose"}, {"hc.tab.previous", "tabprev"}, {"hc.tab.next", "tabnext"},
            {"hc.tab.openParent", "parent"}, {"hc.tab.list", "flat"}, {"hc.tab.menu", "keyboard"}, {"hc.tab.moveToOther", "move"},
            {"hc.tab.rename", "rename"}, {"hc.tab.lock", "lock"}, {"hc.tab.reopen", "undo"}, {"hc.tab.settings", "gear"},
            // 태그(hc-06)
            {"hc.tag.quickEdit", "tag"}, {"hc.tag.view", "tagedit"}, {"hc.tag.save", "save"}, {"hc.tag.revert", "undo"},
            {"hc.tag.detail", "twopanel"}, {"hc.tag.lookup", "chain"}, {"hc.tag.workInfo", "disc"}, {"hc.tag.organize", "organize"},
            {"hc.tag.copy", "copy"}, {"hc.tag.paste", "paste"}, {"hc.tag.extractArt", "image"},
            // 만화 정보
            {"hc.comic.edit", "tagedit"}, {"hc.comic.popup", "tag"}, {"hc.comic.xml", "tag"}, {"hc.comic.remove", "delete"}, {"hc.comic.undo", "undo"},
            // 휴지통
            {"hc.recycle.restore", "undo"}, {"hc.recycle.restoreAll", "undo"}, {"hc.recycle.restoreFolder", "undo"}, {"hc.recycle.empty", "delete"},
            {"hc.recycle.openOriginal", "folderout"},
            // 도구(hc-05 · hc-m-08-*)
            {"hc.media.convert", "convert"}, {"hc.audio.playPause", "playpause"}, {"hc.audio.stop", "stop"},
            {"hc.audio.prev", "prevtrack"}, {"hc.audio.next", "nexttrack"}, {"hc.audio.seekBack", "rewind"},
            {"hc.audio.seekForward", "ffwd"}, {"hc.audio.locate", "locate"}, {"hc.system.processes.open", "chip"},
            {"hc.system.services.open", "service"}, {"hc.navigate.systemEnvironment", "env"}, {"hc.system.registry.open", "registry"},
            {"hc.process.run", "run"}, {"hc.system.followLocation", "locate"}, {"hc.system.startAdminHelper", "shield"},
            // 설정 · 도움말(hc-m-09 · hc-m-10 · hc-x-settings-button)
            {"hc.settings.show", "gear"}, {"hc.menu.edit", "menufile"}, {"hc.menu.reload", "refresh"}, {"hc.app.about", "info"},
            // 오른쪽 단추 메뉴(hc-07)
            {"hc.clipboard.cut", "cut"}, {"hc.clipboard.copy", "copy"}, {"hc.clipboard.paste", "paste"},
        };
        return Keys.value( CommandId );
    }

    /// 기본 메뉴의 하위 메뉴(노드 id) 머리 항목 키.
    inline QString MenuIconKeyForNode( const QString& NodeId )
    {
        static const QHash<QString, QString> Keys{{"archives", "archive"}, {"audio", "music"}, {"system", "wrench"}, {"git", "branch"}};
        return Keys.value( NodeId );
    }

    /// 구역(플러그인 · 자동화 — 다른 곳이 채우는 메뉴) 머리 항목과 그 안의 고정 항목(objectName) 키.
    inline QString MenuIconKeyForSection( const QString& Section )
    {
        static const QHash<QString, QString> Keys{{"plugins", "puzzle"}, {"automation", "bolt"},
            {"tabColor", "tag"}, {"tabLock", "lock"}, {"tabRecent", "history"}, {"tabGroups", "layoutsave"},
            {"hc.menu.wfx.open", "drive"}, {"hc.menu.wdx.query", "info"}, {"hc.menu.dopus.open", "drive"},
            {"hc.menu.dopus.query", "info"}, {"hc.menu.automation", "script"}};
        return Keys.value( Section );
    }

    /// 액션에 메뉴 전용 아이콘 키를 붙인다(fm::ui::Menu 가 메뉴에서만 그린다). 키가 비면 아무것도 하지 않는다.
    inline void SetMenuIcon( QAction* Action, const QString& Key )
    {
        if ( Action && !Key.isEmpty() ) Action->setProperty( fm::style::kMenuIconProperty, Key );
    }
}
