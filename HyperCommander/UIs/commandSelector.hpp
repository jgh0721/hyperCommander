#pragma once
#include <QtWidgets>
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/commandMgr.hpp"

namespace hc::ui {
// The same stable command IDs are used by menus, keyboard and function buttons.
class CommandSelector final : public QComboBox {
public:
    explicit CommandSelector(QWidget* Parent = nullptr, bool IncludeVideo = false) : QComboBox(Parent) {
        setEditable(true); setInsertPolicy(QComboBox::NoInsert); setMinimumContentsLength(14);
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        QMap<QString, QString> Commands;
        for (const auto& Command : hc::defaults::Commands()) {
            if (Command.Name.startsWith(QLatin1String("hc.video."))) continue;
            Commands[CommandId(Command.Name)] = Command.Desc;
        }
        auto* Manager = TyStCommandMgr::GetInstance();
        auto* Owner = Manager->Bridge() ? Manager->Bridge()->For(Parent) : nullptr;
        if (auto* Main = Owner ? Owner->Main() : Manager->GetMainUI()) for (auto* Action : Main->findChildren<QAction*>()) {
            const auto Id = Action->property("hc.commandId").toString();
            if (!Id.isEmpty() && !Id.startsWith("hc.video.")) Commands[Id] = Action->property("hc.baseLabel").toString().isEmpty() ? Action->text().section('\t', 0, 0) : Action->property("hc.baseLabel").toString();
        }
        // Global defaults are initialized before the tag translator is installed.
        for (const auto& Command : hc::tag::TagKeys)
            Commands[QLatin1String(Command.id_)] = QCoreApplication::translate("TagCommands", Command.label_);
        for (auto It = Commands.begin(); It != Commands.end(); ++It) addItem(It.value() + " · " + It.key(), It.key());
        // 영상 명령은 키보드 설정에서만, 재생기 단축키 표의 동작 순서로 보여 준다.
        if (IncludeVideo) {
            for (const auto& Command : hc::video::ShortcutDefaults) {
                const auto Id = QString::fromLatin1(Command.id_);
                addItem(QCoreApplication::translate("VideoCommands", Command.label_) + " · " + Id, Id);
            }
        }
        completer()->setFilterMode(Qt::MatchContains); completer()->setCaseSensitivity(Qt::CaseInsensitive);
        setAccessibleName(tr("명령 이름 또는 ID 찾기"));
    }
    QString Command() const { return currentText() == itemText(currentIndex()) ? currentData().toString() : currentText().trimmed(); }
    void SetCommand(const QString& Id) { const int Index = findData(Id); if (Index >= 0) setCurrentIndex(Index); else setEditText(Id); }
    QSet<QString> Commands() const { QSet<QString> Result; for (int I = 0; I < count(); ++I) Result.insert(itemData(I).toString()); return Result; }
};
}
