#include "stdafx.h"
#include "UniqueLibs/video/service/videoHost.hpp"
#include "UniqueLibs/remote/peer/host/model.hpp"
#include "commonLibs/remote/client/client.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include <QMenu>
#include "UniqueLibs/settings/singleInstance.hpp"
#include "UniqueLibs/settings/openReceiver.hpp"
#include "UniqueLibs/automation/backgroundController.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "commonLibs/columns/valueCache.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include <QStandardPaths>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include "HyperCommander.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "UIs/Components/cmpView.hpp"

#include "cmnHCUtils.hpp"
#include "dlgMain.hpp"

#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"

#include "cmnTypeDefs.hpp"
#include "cmnTypeDefs_Name.hpp"
#include "cmnTypeDefs_Opts.hpp"
#include "externalEditorMgr.hpp"
#include "QtnPlatform.h"
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include <QtitanGrid.h>
#include "solFavoriteDirMgr.hpp"
#include "solTCPluginMgr.hpp"
#include "Modules/mdlFileSystem.hpp"

#include <QtnCommonStyle.h>
#include <utility>

namespace {
void ApplyFonts(const TyColorScheme& Scheme)
{
    // Qt는 앱 기본 글꼴을 바꿀 때 클래스별 글꼴을 지우므로 이 순서를 유지한다.
    const bool Changed = QApplication::font() != Scheme.Dialog_Font || hc::theme::screenCode != Scheme.screenCode_
        || hc::theme::systemGridFont != Scheme.systemGridFont_ || hc::theme::customCodeFont != Scheme.codeFont_;
    hc::theme::screenCode = Scheme.screenCode_;
    hc::theme::customCodeFont = Scheme.codeFont_;
    hc::theme::systemGridFont = Scheme.systemGridFont_;
    QApplication::setFont(Scheme.Dialog_Font);
    QApplication::setFont(Scheme.Menu_Font, "QMenu");
    QApplication::setFont(Scheme.Menu_Font, "QMenuBar");
    // 부모가 있는 팝업도 별도 창이다. 이미 만들어 둔 메뉴에는 클래스 기본값이 남을 수 있다.
    for (auto* Window : QApplication::topLevelWidgets())
        if (auto* Menu = qobject_cast<QMenu*>(Window)) Menu->setFont(Scheme.Menu_Font);
    auto& Theme = fm::style::ThemeManager::instance();
    const int Px = hc::theme::DisplayFontPx(Scheme.Dialog_Font);
    if (Theme.uiFontPx() != Px) Theme.setUiFontPx(Px);
    else if (Changed) emit Theme.fontsChanged();
}

// QApplication owns the proxy, which owns the installed product style (PaperFluentStyle).
// Live Light/Dark changes update tokens without replacing either style object.
class ProductStyle final : public Qtitan::CommonStyle {
public:
    explicit ProductStyle(QStyle* Base) : Qtitan::CommonStyle(Base) {}
    // CommonStyle paints some standard controls itself. Preserve its Qtitan
    // extensions while routing ordinary Qt controls through the product style.
    void drawPrimitive(PrimitiveElement Element, const QStyleOption* Option, QPainter* Painter, const QWidget* Widget = nullptr) const override {
        // Selection already identifies the current item; omit the dotted focus
        // frame while preserving keyboard focus and navigation.
        if (Element == PE_FrameFocusRect) return;
        if (Element >= PE_CustomBase) Qtitan::CommonStyle::drawPrimitive(Element, Option, Painter, Widget);
        else QProxyStyle::drawPrimitive(Element, Option, Painter, Widget);
    }
    void drawControl(ControlElement Element, const QStyleOption* Option, QPainter* Painter, const QWidget* Widget = nullptr) const override {
        if (Element >= CE_CustomBase) Qtitan::CommonStyle::drawControl(Element, Option, Painter, Widget);
        else QProxyStyle::drawControl(Element, Option, Painter, Widget);
    }
    void drawComplexControl(ComplexControl Control, const QStyleOptionComplex* Option, QPainter* Painter, const QWidget* Widget = nullptr) const override {
        if (Control >= CC_CustomBase) Qtitan::CommonStyle::drawComplexControl(Control, Option, Painter, Widget);
        else QProxyStyle::drawComplexControl(Control, Option, Painter, Widget);
    }
    QPalette standardPalette() const override { return baseStyle()->standardPalette(); }
    void polish(QPalette& Palette) override { baseStyle()->polish(Palette); }
    void polish(QApplication* App) override {
        Qtitan::CommonStyle::polish(App);
        App->setPalette(fm::style::ThemeManager::instance().colors().toPalette());
    }
    int pixelMetric(PixelMetric Metric, const QStyleOption* Option = nullptr, const QWidget* Widget = nullptr) const override {
        return Metric >= PM_CustomBase ? Qtitan::CommonStyle::pixelMetric(Metric, Option, Widget) : QProxyStyle::pixelMetric(Metric, Option, Widget);
    }
    QRect subControlRect(ComplexControl Control, const QStyleOptionComplex* Option, SubControl Sub, const QWidget* Widget = nullptr) const override {
        return Control >= CC_CustomBase ? Qtitan::CommonStyle::subControlRect(Control, Option, Sub, Widget) : QProxyStyle::subControlRect(Control, Option, Sub, Widget);
    }
    void Apply(const TyColorScheme& Scheme) {
        using namespace fm::style;
        auto& Manager = ThemeManager::instance();
        {
            ThemeManager::Batch Batch(Manager);
            const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
            const auto Appearance = hc::settings::AppSettings().Read(hc::settings::Section::Appearance).toObject();
            Manager.setColorScheme(hc::theme::ReadProductScheme(Appearance["watercolorTheme"].toObject()));
            Manager.setDarkTitleBar(General["darkTitleBar"].toBool(hc::defaults::DefaultValue("general/darkTitleBar").toBool()));
            Manager.setMonoFont(General["monoFontFamily"].toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()), General["monoFontPx"].toInt(hc::defaults::DefaultValue("general/monoFontPx").toInt()));
            Manager.setScheme(General["themeMode"] == "system" ? ThemeManager::Scheme::System : Scheme.IsDarkMode ? ThemeManager::Scheme::Dark : ThemeManager::Scheme::Light);
            QPixmapCache::clear();
        }
        ApplyFonts(Scheme);
        const auto Accent = Manager.colors()[Token::Accent];
        for (const auto Pair : {qMakePair(Qtitan::GridThemeManager::SortAscendingIcon, false),
                               qMakePair(Qtitan::GridThemeManager::SortDescendingIcon, true)}) {
            QPixmap Pixmap(16, 16); Pixmap.fill(Qt::transparent);
            QPainter Painter(&Pixmap); Painter.setPen(Qt::NoPen); Painter.setBrush(Accent);
            Painter.drawPolygon(Pair.second ? QPolygon{{3, 5}, {13, 5}, {8, 11}} : QPolygon{{3, 11}, {13, 11}, {8, 5}});
            Painter.end(); Qtitan::GridBase::themeManager()->setIcon(Pair.first, QIcon(Pixmap));
        }
        // Grid consumers apply their palette and file colors later in the same
        // signal delivery. Avoid painting an intermediate palette synchronously.
        if (!refreshPending_) {
            refreshPending_ = true;
            QTimer::singleShot(0, this, [this] {
                refreshPending_ = false;
                Qtitan::GridBase::themeManager()->updateViews();
            });
        }
    }
    QSize sizeFromContents(ContentsType Type, const QStyleOption* Option, const QSize& Contents, const QWidget* Widget = nullptr) const override {
        auto Size = Type >= CT_CustomBase ? Qtitan::CommonStyle::sizeFromContents(Type, Option, Contents, Widget) : QProxyStyle::sizeFromContents(Type, Option, Contents, Widget);
        if (Type == CT_ComboBox || Type == CT_LineEdit || Type == CT_SpinBox)
            Size.setHeight(qMax(Size.height(), Option->fontMetrics.height() + 12));
        // 보통 크기 글자 단추도 입력칸과 같은 최소 높이 — 시안3은 단추 · 입력이 모두 28이지만 위 규칙으로 입력칸이
        // 글자 + 12(앱 글꼴 29)가 되어, 찾기 칸 옆 단추가 1 px 낮고 짧아 보였다. 작은 단추(28 미만) · 아이콘만 있는
        // 도구 단추 · 조각 단추는 디자인 높이를 그대로 둔다.
        if ((Type == CT_PushButton || Type == CT_ToolButton) && Size.height() >= 28 && Widget
            && Widget->property(fm::style::props::kSegment).toString().isEmpty()) {
            const auto* Button = qstyleoption_cast<const QStyleOptionButton*>(Option);
            const auto* Tool = qstyleoption_cast<const QStyleOptionToolButton*>(Option);
            const bool HasText = (Button && !Button->text.isEmpty()) || (Tool && !Tool->text.isEmpty() && Tool->toolButtonStyle != Qt::ToolButtonIconOnly);
            if (HasText) Size.setHeight(qMax(Size.height(), Option->fontMetrics.height() + 12));
        }
        if (Type == CT_ComboBox)
            Size.setWidth(qMax(Size.width(), Contents.width() + 32));
        return Size;
    }
    using Qtitan::CommonStyle::polish;
    using Qtitan::CommonStyle::unpolish;
    void polish(QWidget* Widget) override {
        Qtitan::CommonStyle::polish(Widget);
        if (qobject_cast<QComboBox*>(Widget)) {
            if (!Widget->property("hc.originalMinimumHeight").isValid())
                Widget->setProperty("hc.originalMinimumHeight", Widget->minimumHeight());
            Widget->installEventFilter(this);
            fitComboHeight(Widget);
        }
    }
    void unpolish(QWidget* Widget) override {
        Widget->removeEventFilter(this);
        Qtitan::CommonStyle::unpolish(Widget);
    }
    bool eventFilter(QObject* Object, QEvent* Event) override {
        if (Event->type() == QEvent::FontChange || Event->type() == QEvent::ApplicationFontChange)
            if (auto* Widget = qobject_cast<QComboBox*>(Object)) fitComboHeight(Widget);
        return Qtitan::CommonStyle::eventFilter(Object, Event);
    }
    QRect subElementRect(SubElement Element, const QStyleOption* Option, const QWidget* Widget = nullptr) const override {
        // Qtitan measures an editor before assigning its text. Keep the complete
        // content box for editors and persistent controls in empty cells.
        // Persistent controls in a settings table also need the entire empty
        // cell; the delegate has no display text to measure in those cells.
        if (Element == SE_ItemViewItemText && (isGrid(Widget) || (Widget && Widget->property("hc.cellControls").toBool()))) return Option->rect;
        return Element >= SE_CustomBase ? Qtitan::CommonStyle::subElementRect(Element, Option, Widget) : QProxyStyle::subElementRect(Element, Option, Widget);
    }
private:
    static void fitComboHeight(QWidget* Widget) {
        Widget->setMinimumHeight(qMax(Widget->property("hc.originalMinimumHeight").toInt(), Widget->fontMetrics().height() + 12));
        Widget->updateGeometry();
    }
    static bool isGrid(const QWidget* Widget) {
        for (auto* Current = Widget; Current; Current = Current->parentWidget())
            if (Current->property("hc.fileGrid").toBool()) return true;
        return false;
    }
    bool refreshPending_ = false;
};
}

HyperCommanderApp::HyperCommanderApp( int& argc, char** argv )
    : QApplication( argc, argv )
{
    hc::ui::InstallQtTranslation(*this);
    hc::fonts::RegisterBundledFonts();
    auto& Theme = fm::style::ThemeManager::instance();
    Theme.setDesign(hc::theme::ProductDesign);
    Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
    Theme.install(*this);
    hc::columns::ValueCache::Shared(); // Create the shared timer on the GUI thread before model startup.
    auto* Style = new ProductStyle(QApplication::style());
    QApplication::setStyle(Style);

    QApplication::setWindowIcon( QIcon( ":/HyperCommander/Logo" ) );
    QPixmapCache::setCacheLimit( 65535 );

    QCoreApplication::setOrganizationName( "MyHouse" );
    QCoreApplication::setOrganizationDomain( "devtester.com" );
    QCoreApplication::setApplicationName( "HyperCommander" );

    SetEnvironmentVariableW( L"COMMANDER_PATH", QDir::toNativeSeparators( applicationDirPath() ).toStdWString().c_str() );

    const auto Config = hc::settings::Paths();
    if (!Config.error_.isEmpty()) qFatal("Invalid settings path: %s", qPrintable(Config.error_));
    auto& Settings = hc::settings::AppSettings();
    Settings.SetErrorHandler([this](const QString& Error) {
        if (hc::settings::AppSettings().Editing()) return;
        QTimer::singleShot(0, this, [this, Error] { hc::ui::MessageDialog::warning(mainUI, tr("설정 저장 실패"), Error); });
    });
    const bool Hidden=arguments().contains("--background");
    const auto StartupPaths = hc::settings::SingleInstance::Paths(QCoreApplication::arguments());
    if (!QStandardPaths::isTestModeEnabled() && Settings.Read(hc::settings::Section::General).toObject()["singleInstance"].toBool(hc::defaults::DefaultValue("general/singleInstance").toBool())) {
        singleInstance_ = new hc::settings::SingleInstance(this);
        const auto Result = singleInstance_->Start(Config.directory_, StartupPaths, [this](const QJsonArray& Paths) {
            if (!background_) return false;
            showMain();
            return mainUI && (Paths.isEmpty() || mainUI->OpenStartupPaths(Paths));
        },!Hidden);
        if (Result != hc::settings::SingleInstance::Result::Primary) {
            shouldRun_ = false;
            if (Result == hc::settings::SingleInstance::Result::Failed) {
                startupExitCode_ = 1;
                ApplyFonts(TyStColorSchemeMgr::GetInstance()->ForMode(false));
                hc::ui::MessageDialog::warning(nullptr, tr("기존 창 연결 실패"), singleInstance_->Error());
            }
            return;
        }
    }
    hc::startup::Record("app.initialize.begin");
    initialize();
    hc::startup::Record("app.initialize.end");
    const auto Colors = TyStColorSchemeMgr::GetInstance();
    Style->Apply(Colors->Current());
    connect(Colors, &CColorSchemeMgr::sigColorSchemeChanged, this, [Style](const TyColorScheme& Scheme) { Style->Apply(Scheme); });
    connect(styleHints(), &QStyleHints::colorSchemeChanged, this, [](Qt::ColorScheme) {
        auto& Settings = hc::settings::AppSettings();
        if (Settings.Editing() || Settings.Read(hc::settings::Section::General).toObject()["themeMode"] != "system") return;
        auto* Colors = TyStColorSchemeMgr::GetInstance(); Colors->Refresh(); emit Colors->sigColorSchemeChanged(Colors->Current());
    });
    if (!Settings.Exists() && Settings.Writable()) Settings.Commit();

    const auto JobOptions = Settings.CommittedObject()["options"].toObject();
    auto Jobs = hc::operations::FileJobService::Acquire(hc::operations::FileJobService::Events(),
        JobOptions["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()),
        JobOptions["saveJobProgress"].toBool(hc::defaults::DefaultValue("options/saveJobProgress").toBool()),
        JobOptions["jobConcurrency"].toInt(hc::defaults::DefaultValue("options/jobConcurrency").toInt()));
    Jobs->StartMetadataRecovery(Config.directory_);
    inputIndicator_ = std::make_unique<hc::ui::InputIndicatorSettings>(Config.directory_, hc::ui::InputIndicatorSettings::Commander);

    if (!QStandardPaths::isTestModeEnabled()) {
        hc::remote::peer::StartHost(this, Config.directory_, Settings, Jobs);
        background_=new hc::rules::BackgroundController(Settings,Jobs,this,hc::remote::peer::Current());
        connect(this, &QCoreApplication::aboutToQuit, this, &hc::meta::Service::Shutdown);
        auto* Updates=hc::update::UpdateController::Attach(nullptr,[]{return !hc::settings::AppSettings().Editing();});
        Updates->stopBroker_ = [Directory = Config.directory_] {
            const bool VideoStopped = hc::video::StopVideoHostForUpdate(Directory);
            return hc::remote::StopBrokerForUpdate(Directory) && VideoStopped;
        };
        Updates->preparePeers_ = hc::remote::peer::PrepareUpdate;
        Updates->suspendAutomation_=[this](bool Stop){
            if (Stop) background_->PrepareUpdate();
            else { hc::remote::peer::RestoreAfterUpdate(); background_->Restore(); }
        };
        background_->open_=[this]{ showMain(); };
        background_->close_=[this]{return !mainUI || mainUI->RequestExit();};
        openReceiver_ = std::make_unique<hc::settings::OpenReceiver>(this,
            [this] { return mainUI ? mainUI->ActiveTabCount() : 0; },
            [this](const hc::settings::OpenRequest& Request) {
                showMain();
                if (!Request.mediaFile_.isEmpty()) {
                    // 대기 중에 파일이 없어졌으면 빈 변환 창을 열지 않는다.
                    auto* Watch = new QFutureWatcher<bool>(mainUI);
                    connect(Watch, &QFutureWatcher<bool>::finished, mainUI, [this, Watch, Path = Request.mediaFile_] {
                        Watch->deleteLater();
                        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
                        if (Bridge && Watch->result()) Bridge->OpenMediaDialogForFile(Path);
                        else if (mainUI) mainUI->statusBar()->showMessage(tr("미디어 변환 창을 열지 못했습니다."), 5000);
                    });
                    Watch->setFuture(QtConcurrent::run([Path = Request.mediaFile_] { return QFileInfo(Path).isFile(); }));
                } else if (!Request.page_.isEmpty()) mainUI->ShowSearchSettings(Request.page_);
                else if (!Request.folder_.isEmpty()) mainUI->OpenStartupPaths(Request.Paths());
            });
        if (!openReceiver_->Start(hc::settings::OpenScope(applicationDirPath(), Config.directory_)))
            qWarning() << "HC open request listener unavailable";
        if (Hidden) {
            setQuitOnLastWindowClosed(false);
            background_->Window(false);
            if (!background_->KeepAlive()) shouldRun_=false;
            return;
        }
    }
    else connect(this, &QCoreApplication::aboutToQuit, this, &hc::meta::Service::Shutdown);
    showMain();
    hc::startup::Record("window.show");
    if(hc::startup::Enabled()){auto* Timer=new QTimer(this);Timer->setSingleShot(true);connect(Timer,&QTimer::timeout,this,[]{hc::startup::Flush();});Timer->start(20000);}
    if (!QStandardPaths::isTestModeEnabled() && !StartupPaths.isEmpty())
        QTimer::singleShot(0, mainUI, [this, StartupPaths] { mainUI->OpenStartupPaths(StartupPaths); });
    if (!Settings.Error().isEmpty() || !Settings.Issues().isEmpty())
        mainUI->statusBar()->showMessage(tr("설정 확인 필요: %1 %2").arg(Settings.Error(), Settings.Issues().join(", ")));
}

///////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////

HyperCommanderApp::~HyperCommanderApp()
{
    // The tray menu can still hold focus after Exit. Destroy it while
    // QApplication can deliver focus events, before QObject deletes children.
    delete std::exchange(background_, nullptr);
}

void HyperCommanderApp::showMain()
{
    if (background_) background_->Window(true);
    if (!mainUI) {
        mainUI=new QMainUI;
        if (background_) mainUI->setAttribute(Qt::WA_DeleteOnClose);
        connect(mainUI,&QObject::destroyed,this,[this] { mainUI=nullptr; });
    }
    if (mainUI->isMinimized()) mainUI->showNormal();
    else mainUI->show();
    if (openReceiver_) openReceiver_->MarkMain(mainUI->winId());
    mainUI->raise();
    mainUI->activateWindow();
}

void HyperCommanderApp::initialize()
{
    const auto StCommandMgr = TyStCommandMgr::GetInstance();
    const auto StColorSchemeMgr = TyStColorSchemeMgr::GetInstance();

    TyStExternalEditorMgr::GetInstance()->Refresh();
    TyStPlugInMgr::GetInstance()->Refresh();
    TyStFavoriteDirMgr::GetInstance()->Refresh();

    StCommandMgr->Refresh();
    StColorSchemeMgr->Refresh();
}

bool HyperCommanderApp::notify(QObject* Receiver,QEvent* Event)
{
    if(!hc::startup::Enabled()||Event->type()!=QEvent::Paint)return QApplication::notify(Receiver,Event);
    QPointer<CGridView> View;
    for(auto* Object=Receiver;Object;Object=Object->parent())if((View=qobject_cast<CGridView*>(Object)))break;
    const bool Result=QApplication::notify(Receiver,Event);
    // Qt paint delivery has returned. This is not a DWM presentation fence.
    if(View)View->StartupPaintCompleted();return Result;
}
