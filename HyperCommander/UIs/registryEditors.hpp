#pragma once

/// 고유 라이브러리
#include "UniqueLibs/ui/pathListEditor.hpp"
/// 공통 라이브러리
#include "commonLibs/system/registryValue.hpp"
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>
#include <QJsonObject>

class QStackedWidget;
namespace fm::ui { class TextField; class MultilineField; class UnsignedNumberEdit; class HexBufferEditor; class DataInterpreter; class Label; class Button; }
namespace hc::registry {
// A draft owns its original bytes. Selection changes cannot silently overwrite
// it: SetValue refuses while modified/busy, until the caller resolves the draft.
class RegistryValueEditor final : public QWidget
{
    Q_OBJECT
public:
    explicit RegistryValueEditor(QWidget* Parent = nullptr);
    bool SetValue(const RegistryValue& Value, bool PathValue = false);
    RegistryResult<RegistryValue> Draft() const;
    bool IsModified() const;
    // 값과 캐럿은 암호화할 본문에만 넣는다. 저장은 사용자가 명시적으로 요청할 때만 한다.
    QJsonObject CaptureInput() const;
    bool RestoreInput(const QJsonObject& Input);
    void Rebase(const RegistryValue& Current);
    void SetBusy(bool Busy);
    void SetPathResolver(hc::ui::PathResolver Resolver);
    void SetExpandedText(const QString& Expanded, const QString& Warning = {});
    void Discard();
    void AcceptSaved(const RegistryValue& Saved);
    void ShowError(const QString& Error);
    void FocusEditor();
signals:
    void SaveRequested(const hc::registry::RegistryValue& Original, const hc::registry::RegistryValue& Draft);
    void CancelRequested();
    void ModifiedChanged(bool Modified);
    void caretChanged();
    void ExpansionRequested(const QString& Raw);
private:
    void changed();
    RegistryValue original_;
    std::optional<RegistryValue> expected_;
    QStackedWidget* pages_;
    fm::ui::TextField* text_;
    fm::ui::MultilineField* multi_;
    fm::ui::UnsignedNumberEdit* number_;
    fm::ui::HexBufferEditor* hex_;
    fm::ui::DataInterpreter* interpreter_;
    hc::ui::PathListEditor* path_;
    fm::ui::Label* heading_;
    fm::ui::Label* warning_;
    fm::ui::Label* expanded_;
    fm::ui::Button* save_;
    fm::ui::Button* cancel_;
    enum Page { Text, Multi, Number, Binary, Path } page_ = Binary;
    bool loading_ = false, busy_ = false, loaded_ = false, pathValue_ = false;
};
}
