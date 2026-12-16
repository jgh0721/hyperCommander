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
