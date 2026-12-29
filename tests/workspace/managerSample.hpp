#pragma once

/// 고유 라이브러리
#include "UniqueLibs/workspace/layoutTree.hpp"
#include "UniqueLibs/workspace/ui/workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

// 시안의 예와 같은 자료.
namespace hc::tests::workspace {
using namespace hc::ui::workspace;
using Preset = hc::workspace::PanelLayout::Preset;

inline Entry MakeEntry(int Number, const QString& Name, const QString& Icon, Preset Kind, const QStringList& Panels, const QList<QStringList>& Tabs)
{
    Entry Result;
    Result.id_ = QStringLiteral("ws%1").arg(Number ? Number : 10);
    Result.name_ = Name;
    Result.icon_ = Icon;
    Result.number_ = Number;
    const int Count = hc::workspace::PanelLayout::PresetCount(Kind);
    QStringList Ids;
    for (int At = 0; At < Count; ++At) Ids.append(QStringLiteral("%1-p%2").arg(Result.id_).arg(At + 1));
    const auto Placed = hc::workspace::PanelLayout::Make(Kind, Ids).Arrange(QRect(0, 0, 10000, 10000), 0, [](const QString&) { return QSize(); });
    for (int At = 0; At < Count; ++At) {
        PanelEntry Panel;
        Panel.id_ = Ids[At];
        Panel.name_ = Panels.value(At);
        const auto Area = Placed.panels_.value(Panel.id_);
        Panel.area_ = QRectF(Area.x() / 10000.0, Area.y() / 10000.0, Area.width() / 10000.0, Area.height() / 10000.0);
        Panel.current_ = At == 0;
        for (const auto& Title : Tabs.value(At)) {
            TabEntry Tab;
            Tab.id_ = QStringLiteral("%1-t%2").arg(Panel.id_).arg(Panel.tabs_.size() + 1);
            const auto Parts = Title.split('|');
            Tab.title_ = Parts[0];
            Tab.place_ = Parts.value(1);
            Tab.tool_ = Tab.place_.isEmpty();
            Tab.icon_ = WorkspaceIcon(Tab.tool_ ? Icon : QStringLiteral("folder"), nullptr);
            Panel.tabs_.append(Tab);
        }
        Result.panels_.append(Panel);
    }
    return Result;
}

inline QList<Entry> FiveEntries()
{
    QList<Entry> Result{
        MakeEntry(1, "파일 관리", "folder", Preset::SideBySide, {"왼쪽 패널", "오른쪽 패널"},
            {{"PhotoNote|C:\\Projects\\PhotoNote", "문서|C:\\Users\\DevTester\\Documents", "내려받기|C:\\Users\\DevTester\\Downloads"}, {"문서 백업|E:\\백업\\문서 백업", "사진|E:\\사진"}}),
        MakeEntry(2, "PhotoNote", "git", Preset::One, {""}, {{"Git · PhotoNote", "src|D:\\Work\\src", "src @ v1.4.0"}}),
        MakeEntry(3, "서버", "terminal", Preset::OneAndTwo, {"서비스 로그", "데이터베이스", "파일"}, {{"web01"}, {"db01"}, {"nginx|/etc/nginx", "web02"}}),
        MakeEntry(4, "문서", "document", Preset::NarrowWide, {"왼쪽 패널", "오른쪽 패널"}, {{"원고|D:\\원고"}, {"원고.md", "차례.md", "참고.md", "메모.txt"}}),
        MakeEntry(5, "사진 정리", "picture", Preset::OneAndTwo, {"원본", "고른 사진", "NAS 백업"},
            {{"2026-12|D:\\사진\\2026-12", "휴대폰|D:\\사진\\휴대폰"}, {"가족|D:\\사진\\고른 사진", "여행|D:\\사진\\여행"}, {"가족 사진|\\\\nas\\photo\\가족 사진", "보관|\\\\nas\\보관"}}),
    };
    Result[0].current_ = Result[0].opened_ = true;
    Result[0].badge_ = Badge::Copy;
    Result[0].badgeText_ = "복사 64%";
    Result[2].badge_ = Badge::Terminal;
    Result[2].badgeText_ = "터미널 3개";
    Result[3].badge_ = Badge::Unsaved;
    Result[3].badgeText_ = "저장 안 함 1";
    Result[0].panels_[0].tabs_[0].selection_ = "파일 없음";
    return Result;
}

inline QList<Entry> WindowEntries(bool Detached = false)
{
    auto Values = FiveEntries();
    for (auto& Item : Values) {
        Item.current_ = Item.number_ == (Detached ? 3 : 4);
        Item.otherWindow_ = Item.number_ == (Detached ? 4 : 3);
        Item.opened_ = Item.current_ || Item.otherWindow_;
        Item.detached_ = Item.number_ == 3;
        Item.canDetach_ = !Item.otherWindow_ && !Item.detached_;
    }
    return Values;
}

inline QList<ClosedEntry> ClosedEntries()
{
    const auto Now = QDateTime::currentDateTime();
    return {{"ws3", "서버", "terminal", Now, 3, 5}, {"summer", "여름 여행 고르기", "picture", Now.addDays(-1), 2, 3},
        {"move", "이사 준비", "folder", QDateTime(QDate(2025, 12, 21), QTime(12, 0)), 2, 6}};
}

inline QList<Entry> TenEntries()
{
    auto Result = FiveEntries();
    Result.append(MakeEntry(6, "번역", "document", Preset::NarrowWide, {}, {{"원문|D:\\번역\\원문", "용어|D:\\번역\\용어"}, {"번역본.md", "메모.md"}}));
    Result.append(MakeEntry(7, "회계", "folder", Preset::SideBySide, {}, {{"영수증|D:\\회계\\영수증"}, {"2026 장부|D:\\회계\\2026 장부", "세금|D:\\회계\\세금"}}));
    Result.append(MakeEntry(8, "음악 정리", "music", Preset::OneAndTwo, {}, {{"새 음악|D:\\음악\\새 음악", "변환|D:\\음악\\변환"}, {"앨범|D:\\음악\\앨범"}, {"재생 목록|D:\\음악\\재생 목록", "표지|D:\\음악\\표지"}}));
    Result.append(MakeEntry(9, "시험 PC", "server", Preset::SideBySide, {}, {{"시험 PC|\\\\test-pc\\C"}, {"배포 파일|D:\\배포"}}));
    Result.append(MakeEntry(0, "오래된 자료", "folder", Preset::One, {}, {{"보관|D:\\보관"}}));
    return Result;
}

inline QList<FolderEntry> RecentFolders() { return {{"docs", "C:\\Projects\\PhotoNote\\docs"}, {"build", "C:\\Projects\\PhotoNote\\build"}, {"세금 자료", "D:\\회계\\세금 자료"}}; }
}
