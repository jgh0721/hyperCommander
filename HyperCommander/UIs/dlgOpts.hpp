#pragma once
namespace hc::index { class IndexOptions; }

#include "cmnTypeDefs_Opts.hpp"
#include "cmnUiUtils.hpp"

#include "ui_dlgOpts.h"

struct TyColorScheme;
namespace hc::books { class BookOptions; }
namespace hc::git::ui { class SettingsPage; }
class QPluginManagementPage;
class CGridView;
class QtColumnProfileEditor;
namespace hc::remote::ui { class Connections; }
namespace hc::passwords { class SettingsPage; }
namespace hc::video { class VideoSettingsPage; }
namespace hc::ui { class SettingsSearch; class OsIntegrationSettings; class AliasBackend; class ProcessServiceSettingsPage; class AudioSettingsPage; class FileColorRulesPage; class ThumbnailSettingsPage; class MenuBarSettingsPage; class FontSettingsPage; class ThemeSettingsPage; class KeyboardSettingsPage; class SoloSettingsPage; class TabSettingsPage; }
namespace hc::ui::workspace { class CWorkspaceSettingsPage; }


class QMainOpts : public nsHC::QBaseUI
{
    Q_OBJECT
public:
    QMainOpts( QWidget* parent = Q_NULLPTR, Qt::WindowFlags flags = Qt::FramelessWindowHint, hc::ui::AliasBackend* Backend = nullptr );

    ~QMainOpts() override;
    void SetListView(CGridView* View);
    // FlatProfile이 있으면 그 평면 폴더 세트를 고른 상태로 연다.
    void ShowTagServices();
    void ShowComicSettings();
    void ShowSearchPage(const QString& Page);
    void ShowListSettingsPage(const QUuid& FlatProfile = {});
    void ShowPluginSettingsPage(const QString& Binary = {}, bool Review = false);

    Q_INVOKABLE void                    LoadSettings();
    Q_INVOKABLE bool                    SaveSettings();
    Q_INVOKABLE void                    SaveSettings_PluginList();
    Q_INVOKABLE void                    RefreshPluginList();

signals:
    void                                NotifyColorSchemeChanged( const TyColorScheme& ColorScheme );

protected slots:

    ///////////////////////////////////////////////////////////////////////////////
    /// TitleBar

    void                                on_btnClose_clicked( bool checked = false );

    ///////////////////////////////////////////////////////////////////////////////
    /// Left

    void                                on_lstOptCate_currentItemChanged( QListWidgetItem* Current, QListWidgetItem* Previous );

    ///////////////////////////////////////////////////////////////////////////////
    /// Content

    

    /// Page = pgPluginManage

    void                                on_btnAddWLX_clicked( bool checked = false );
    void                                on_btnRemoveWLX_clicked( bool checked = false );

    ///////////////////////////////////////////////////////////////////////////////
    /// Footer

    void                                on_btnOK_clicked( bool checked = false );
    void                                on_btnCancel_clicked( bool checked = false );
    void                                on_btnApply_clicked( bool checked = false );

private:
    void                                initialize();
    void rememberVisitedPages();
    QStringList visitedPages_;
    void refreshTagCacheUsage();
    void verifyTagCache();
    quint64 tagUsageGeneration_ = 0;
    void initializeDesignPages(hc::ui::AliasBackend* Backend);
    hc::ui::SettingsSearch* search_ = nullptr;
    hc::ui::OsIntegrationSettings* aliases_ = nullptr;
    void loadDisplayAppearance(const TyColorScheme& Scheme);
    void storeDisplayAppearance(QJsonObject& Appearance) const;
    QJsonObject committedSettings_;
    hc::ui::FontSettingsPage* fontSettings_ = nullptr;
    hc::ui::ThemeSettingsPage* themeSettings_ = nullptr;
    hc::ui::KeyboardSettingsPage* keyboardSettings_ = nullptr;
    hc::ui::SoloSettingsPage* soloSettings_ = nullptr;
    hc::ui::TabSettingsPage* tabSettings_ = nullptr;
    hc::ui::workspace::CWorkspaceSettingsPage* workspaceSettings_ = nullptr;
    hc::remote::ui::Connections* connections_ = nullptr;
    hc::passwords::SettingsPage* passwordSettings_ = nullptr;

    hc::ui::MenuBarSettingsPage* menuSettings_ = nullptr;
    hc::ui::ThumbnailSettingsPage* thumbnailSettings_ = nullptr;
    hc::books::BookOptions* books_ = nullptr;
    hc::git::ui::SettingsPage* gitSettings_ = nullptr;
    hc::ui::AudioSettingsPage* audioSettings_ = nullptr;
    hc::video::VideoSettingsPage* videoSettings_ = nullptr;
    hc::ui::ProcessServiceSettingsPage* processServiceSettings_ = nullptr;
    hc::ui::FileColorRulesPage* fileColors_ = nullptr;
    QComboBox* defaultConflict_ = nullptr;
    QCheckBox* defaultDetailed_ = nullptr;
    QCheckBox* defaultClose_ = nullptr;
    QCheckBox* defaultMetadata_ = nullptr;
    QCheckBox* defaultVerify_ = nullptr;
    QCheckBox* defaultAcl_ = nullptr;
    QCheckBox* defaultStreams_ = nullptr;
    QLineEdit* defaultPattern_ = nullptr;
    QSpinBox* defaultSpeed_ = nullptr;
    QLabel* defaultCopyError_ = nullptr;

    QCheckBox* inverseCursor_ = nullptr;
    QCheckBox* inverseSelection_ = nullptr;

    Ui::dlgOpts                         ui;
    QPointer<CGridView> listView_;
    QComboBox* listDefault_ = nullptr;
    QComboBox* oneLineSeparator_ = nullptr;
    QComboBox* twoLineSeparator_ = nullptr;
    QComboBox* listDensity_ = nullptr;
    QComboBox* listElide_ = nullptr;
    QComboBox* networkFieldConditions_ = nullptr;
    QComboBox* rightClickMenu_ = nullptr;
    QCheckBox* listNameBelow_ = nullptr;
    QSpinBox* listAutoWidth_ = nullptr;
    QSpinBox* listAutoPercent_ = nullptr;
    QLabel* listScope_ = nullptr;
    QWidget* listCard_ = nullptr;
    QPushButton* useListDefault_ = nullptr;
    bool resetListModeDraft_ = false;
    bool filePanelSupported_ = true;
    bool themeModeEdited_ = false;
    QtColumnProfileEditor* columnEditor_ = nullptr;
    QCheckBox* focusPreviousDirectory_ = nullptr;
    QButtonGroup* iconModes_ = nullptr;
    QCheckBox* specialFolderIcons_ = nullptr;
    QCheckBox* virtualFolderIcons_ = nullptr;
    QCheckBox* explorerDefaultIcons_ = nullptr;
    QCheckBox* iconOverlays_ = nullptr;
    QButtonGroup* directoryStyles_ = nullptr;
    hc::index::IndexOptions* indexOptions_ = nullptr;
    QPluginManagementPage* pluginManagement_ = nullptr;
};
