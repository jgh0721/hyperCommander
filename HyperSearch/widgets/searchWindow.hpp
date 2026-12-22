#pragma once

/// 모듈
#include "core/searchSettings.hpp"
#include "core/completionModel.hpp"
#include "runtime/indexSession.hpp"
#include "runtime/searchInstance.hpp"
#include "runtime/settingsController.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

namespace fm::dock { class DockManager; class DockWidget; }
class QAbstractButton;
class QLabel;
class QVBoxLayout;
class QMenu;

namespace hc::search
{
    class FilterPanel;
    class PreviewPane;
    class RefineBar;
    class QueryCompleter;
    class CountRequests;
    class SearchQueryEdit;
    class ResultView;
    class HcBridge;
    class HcSettingsReader;
    class Strip;

    struct WindowServices {
        OpenIndex open_;
        HcBridge* bridge_ = nullptr;
        SearchSettings* settings_ = nullptr;
        QStringList folders_;
        bool automatic_ = false;
        QJsonArray volumes_;
        QJsonObject product_;
        std::function<bool(QString,QStringList)> fileAction_;
        QStringList fields_;
        QString viewerConfig_;
        std::function<QString(const QString&)> previewSource_;
        std::function<SettingsResult(Preferences)> apply_;
        HcSettingsReader* reader_ = nullptr;
    };

    struct Condition {
        QString key_, value_, expression_;
    };

    class SearchWindow final : public QWidget
    {
        Q_OBJECT
    public:
        explicit SearchWindow(WindowServices Services = {});
        ~SearchWindow() override;
        void Present(const Launch& Request, bool AllVolumes = false);
        void SetResident(bool Resident) { resident_ = Resident; }
        const QString& Query() const { return query_; }
        const QString& Scope() const { return scope_; }
        void RequestSettings();
        void SetConditions(QList<Condition> Chips);
        void Select(int Row);
        IndexSession* Session() const { return session_; }

    signals:
        void settingsRequested();
        void settingsPageRequested(QString Page);
        void closed();

    protected:
        bool eventFilter(QObject* Object, QEvent* Event) override;
        void closeEvent(QCloseEvent* Event) override;
        void showEvent(QShowEvent* Event) override;
        void hideEvent(QHideEvent* Event) override;
        void keyPressEvent(QKeyEvent* Event) override;

    private:
        void buildBar(QVBoxLayout* Layout);
        void buildMenus(QVBoxLayout* Layout);
        void bindKeys();
        void openLocation(const QString& Path);
        void applyPreferences();
        void refreshAppearance();
        void applyDocks(const QJsonObject& Before);
        void buildStatus(QVBoxLayout* Layout);
        void buildDocks(QWidget* Center);
        void saveDocks();
        void destroyDocks();
        void collapseFilter();
        void updateDocks();
        void toggleDock(const QString& Name);
        void setGroups();
        void syncConditions();
        void filterRows(bool Reset);
        void refine();
        void beginSearch(bool Now);
        void escape();
        void resetSearch();
        void searchDefaults();
        void readQuery(bool Now);
        void showMenu(int Index);
        void context(int Column, QPoint Global);
        void fileAction(const QString& Id, QString PreviewPath = {});
        void recordOpen(const QString& Query);
        void fillMenu(QMenu* Menu, int Index);
        void run(const QString& Command);
        void save();
        void restore(const SavedSearch& Saved);
        bool persist(const SearchHistory& History);
        void changePage(const QString& Page, const QJsonObject& Changes);
        void search(bool Now);
        void buildCompletion();
        void complete(bool Force = false);
        void hideCompletion();
        void updateCompletion();
        void acceptCompletion(int Index);
        void receiveRows();
        void updateBar();
        void updateStatus();
        void updateChips();
        QString combined() const;
        void syncLineButtons();
        QString scopeLabel() const;
        const index::SearchRow* selected() const;
        WindowServices services_;
        Preferences prefs_;
        SearchInput input_;
        QString query_, scope_, hcScope_;
        bool resident_ = false, content_ = false;
        quint32 options_ = 0;
        int selected_ = -1, headColumn_ = -1;
        ResultView* results_ = nullptr;
        IndexSession* session_ = nullptr;
        SearchQueryEdit* edit_ = nullptr;
        QueryCompleter* popup_ = nullptr;
        CountRequests* counts_ = nullptr;
        CompletionInput candidates_;
        Suggestions choices_;
        QString valueField_, jump_;
        QStringList rowConditions_;
        QString rowScope_;
        QList<index::SearchRow> rows_;
        quint64 generation_ = 0;
        bool exhausted_ = false, suggesting_ = false, updatingResults_ = false;
        QWidget *field_ = nullptr, *conditions_ = nullptr;
        QLabel* count_ = nullptr;
        QHash<QString, QAbstractButton*> buttons_;
        QList<Condition> chips_;
        fm::dock::DockManager* docks_ = nullptr;
        fm::dock::DockWidget *filterDock_ = nullptr, *previewDock_ = nullptr;
        QWidget* shade_ = nullptr;
        FilterPanel* panel_ = nullptr;
        PreviewPane* preview_ = nullptr;
        RefineBar* refine_ = nullptr;
        Facets groups_;
        FacetCounter counter_{Facets{}};
        FacetCounts facets_;
        QList<qsizetype> stepCounts_;
        qsizetype processed_ = 0;
        bool remote_ = false, fetching_ = false, pendingSearch_ = false;
        QList<QAbstractButton*> menus_;
        Strip *banner_ = nullptr, *body_ = nullptr, *status_ = nullptr;
    };

    void InstallSearchTheme(const QJsonObject& Product, const QJsonObject& Fonts);
}
