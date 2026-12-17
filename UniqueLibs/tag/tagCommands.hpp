#pragma once

#include <QtCore>

class CmpPanel;
namespace hc::tag
{
    struct Command {
        const char* id_;
        const char* label_;
        bool fileMenu_;
        QKeyCombination shortcut_{Qt::Key_unknown};
    };

    inline constexpr Command Commands[]{
        {"hc.tag.quickEdit",QT_TRANSLATE_NOOP("TagCommands","빠른 태그 편집"),true,Qt::CTRL|Qt::ALT|Qt::Key_T},
        {"hc.tag.view",QT_TRANSLATE_NOOP("TagCommands","태그 편집기에서 열기"),true},
        {"hc.tag.save",QT_TRANSLATE_NOOP("TagCommands","저장"),false},
        {"hc.tag.revert",QT_TRANSLATE_NOOP("TagCommands","되돌리기"),false},
        {"hc.tag.detail",QT_TRANSLATE_NOOP("TagCommands","두 패널로 보기"),false},
        {"hc.tag.lookup",QT_TRANSLATE_NOOP("TagCommands","매칭"),false},
        {"hc.tag.workInfo",QT_TRANSLATE_NOOP("TagCommands","작품 정보"),false},
        {"hc.tag.organize",QT_TRANSLATE_NOOP("TagCommands","메타데이터로 정리…"),true},
        {"hc.tag.copy",QT_TRANSLATE_NOOP("TagCommands","태그 복사"),true},
        {"hc.tag.paste",QT_TRANSLATE_NOOP("TagCommands","태그 붙여넣기…"),true},
        {"hc.tag.extractArt",QT_TRANSLATE_NOOP("TagCommands","아트워크 추출…"),true}
    };

    inline constexpr Command TagKeys[]{
        {"hc.tagView.edit",QT_TRANSLATE_NOOP("TagCommands","현재 칸 편집"),false},
        {"hc.tagView.focus",QT_TRANSLATE_NOOP("TagCommands","목록과 편집 영역 사이 이동"),false},
        {"hc.tagView.nextField",QT_TRANSLATE_NOOP("TagCommands","다음 필드 또는 반대 패널"),false},
        {"hc.tagView.previousField",QT_TRANSLATE_NOOP("TagCommands","이전 필드 또는 반대 패널"),false},
        {"hc.tagView.cancel",QT_TRANSLATE_NOOP("TagCommands","필드 입력 취소 또는 목록으로"),false},
        {"hc.tagView.next",QT_TRANSLATE_NOOP("TagCommands","확정 후 다음 파일"),false},
        {"hc.tagView.previous",QT_TRANSLATE_NOOP("TagCommands","확정 후 이전 파일"),false},
        {"hc.tagView.open",QT_TRANSLATE_NOOP("TagCommands","파일 열기 또는 값 확정"),false},
        {"hc.tagView.menu",QT_TRANSLATE_NOOP("TagCommands","행 문맥 메뉴"),false},
        {"hc.tagView.properties",QT_TRANSLATE_NOOP("TagCommands","Windows 속성"),false},
        {"hc.tagView.tab1",QT_TRANSLATE_NOOP("TagCommands","태그 탭"),false},
        {"hc.tagView.tab2",QT_TRANSLATE_NOOP("TagCommands","아트워크 탭"),false},
        {"hc.tagView.tab3",QT_TRANSLATE_NOOP("TagCommands","원본 탭"),false},
        {"hc.tagView.tab4",QT_TRANSLATE_NOOP("TagCommands","기술 탭"),false},
        {"hc.tagView.tab5",QT_TRANSLATE_NOOP("TagCommands","가사 탭"),false},
        {"hc.tagView.tab6",QT_TRANSLATE_NOOP("TagCommands","매칭 탭"),false},
    };

    inline constexpr auto TagViewScope=QT_TRANSLATE_NOOP("TagCommands","태그 보기");
    inline constexpr auto ResetScopeTip=QT_TRANSLATE_NOOP("TagCommands","선택한 보기 범위의 사용자 키만 지웁니다. 다른 범위의 키는 그대로 둡니다.");
    inline constexpr auto EngineApprovalFailure=QT_TRANSLATE_NOOP("TagCommands","태그 엔진 승인 실패");

    inline QJsonObject TagMenu()
    {
        QJsonArray Items;
        for (const auto& C : Commands) {
            const QString Id=QLatin1StringView(C.id_);
            Items.append(QJsonObject{{"id","tag"+Id.section('.',-1)},{"command",Id},
                {"label",QCoreApplication::translate("TagCommands",C.label_)}});
        }
        return {{"id","tag"},{"label",QCoreApplication::translate("UserMenu","태그(&G)")},{"items",Items}};
    }

    inline bool InsertTagMenu(QJsonArray& Menus)
    {
        qsizetype At=Menus.size();
        for (qsizetype I=0;I<Menus.size();++I) {
            const auto Object=Menus[I].toObject();
            if (Object["id"]=="tag" || QJsonDocument(Object).toJson().contains("hc.tag.")) return false;
            if (Object["id"]=="tools") At=I;
        }
        Menus.insert(At,TagMenu());
        return true;
    }

    bool CanInvoke(CmpPanel* Panel,const QString& Id);
    void Invoke(CmpPanel* Panel,const QString& Id,const QModelIndex& Cursor);
}
