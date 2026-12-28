#pragma once

/// UIs
#include "cmpView.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"
namespace hc::ui { class DraftNotice; }
/// 공통 라이브러리
#include "commonLibs/system/registryAccess.hpp"
#include "UniqueLibs/registry/registryLinks.hpp"
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>

class CRegistryView;
class QFormLayout;
class QLabel;
class QStackedWidget;
class QTabWidget;
namespace fm::ui { class Label; class Button; }
namespace hc::registry { class RegistryValueEditor; class RegistryPolicyEditor; class RegistryLinkPane; }
class CRegistryDetailView final : public CViewT
{
    Q_OBJECT
public:
    explicit CRegistryDetailView(QWidget* Parent = nullptr);
    void SetSource(CRegistryView* Source);
    CRegistryView* Source() const;
    void Update();
    QJsonObject CaptureView() const;
    void RestoreView( const QJsonObject& State );
    std::optional<hc::workspace::Draft> CaptureDraft() const;
    bool RestoreDraft( const hc::workspace::Draft& Item );
    void ShowExpired( const hc::workspace::Draft& Item, int Days );
    void ShowUnreadable( int Count );
    bool Park() const { return !busy_; }
    bool RequestClose();
    void CloseView() override;
    void EnsureKeyboardFocusOnView() const override;
    void ShowData(bool Focus = true);
    void ShowDescription();
    void ShowLinks(bool Follow = false);
    void SetBusy(bool Busy);
    void PolicySaveFinished(const QString& Error = {});
    hc::registry::RegistryPolicyEditor* PolicyEditor() const { return policyEditor_; }
    void SaveFinished(const hc::registry::RegistryValue& Value, const QString& Error = {});
    hc::registry::RegistryValueEditor* Editor() const { return editor_; }
    const std::optional<hc::registry::RegistryLocation>& Location() const { return location_; }
    void SetDescription(const QString& Text);
    void SetLinks(const QString& Text);
signals:
    void draftChanged();
    void removeUnreadableRequested();
    void PolicySaveRequested();
    void PolicyCancelRequested();
    void LinkRequested(const hc::registry::RegistryLink& Link);
    void SaveRequested(const hc::registry::RegistryLocation& Location, const hc::registry::RegistryValue& Original,
        const hc::registry::RegistryValue& Draft);
private:
    void checkDraft();
    void discardDraft();
    hc::ui::DraftNotice* recovery_;
    std::optional<hc::workspace::Draft> pending_;
    QMetaObject::Connection waiting_;
    bool modified_ = false;
    QPointer<CRegistryView> source_;
    std::optional<hc::registry::RegistryLocation> location_;
    void showFacts(const QVector<QPair<QString, QString>>& Facts, const QVector<QPair<QString, QString>>& Key, const QString& KeyText = {});
    void setSubtitle(const QString& Text);
    QLabel* title_;
    fm::ui::Label* subtitle_;
    fm::ui::Label* notice_;
    QLabel* description_;
    QFormLayout* facts_;
    hc::registry::RegistryLinkPane* links_;
    QLabel* keyInfo_;
    QFormLayout* keyFacts_;
    QTabWidget* tabs_;
    fm::ui::Button* edit_;
    fm::ui::Button* export_;
    QStackedWidget* dataPages_;
    hc::registry::RegistryPolicyEditor* policyEditor_;
    hc::registry::RegistryValueEditor* editor_;
    QString shownId_;
    quint64 expansionGeneration_ = 0;
    bool busy_ = false;
};
