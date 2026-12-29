#include "stdafx.h"
#include "cmpPanelGit.hpp"
#include "dlgOpts.hpp"
#include "bookOptions.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/qtWorkspaceRestore.hpp"
#include "UniqueLibs/tag/tagSettingsPage.hpp"
#include "UniqueLibs/comic/comicSettingsPage.hpp"
#include "UniqueLibs/tag/tagFont.hpp"
#include "UniqueLibs/ProductContants.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/quickFindSettings.hpp"
#include "UniqueLibs/indexStartup.hpp"
#include "UniqueLibs/indexEngine.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "indexOptions.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/settings/updateSettings.hpp"
#include <fmfilelist/RecordPreview.h>
#include "thumbnailSettingsPage.hpp"
#include "audioSettingsPage.hpp"
#include "UniqueLibs/video/ui/videoSettingsPage.hpp"
#include "processServiceSettingsPage.hpp"
#include "Components/cmpSystemView.hpp"
#include "UniqueLibs/systemSessionService.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/workspace/ui/panelHead.hpp"
#include "UniqueLibs/workspace/ui/workspaceSettingsPage.hpp"
#include "workspaceUi.hpp"
#include "dlgMain.hpp"
#include "appWindows.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
#include "menuBarSettingsPage.hpp"
#include "themeSettingsPage.hpp"
#include "fontSettingsPage.hpp"
#include "keyboardSettingsPage.hpp"
#include "soloSettingsPage.hpp"
#include "tabSettingsPage.hpp"
#include "soloMode.hpp"
#include "osIntegrationSettings.hpp"
#include "settingsSearch.hpp"
#include "dlgRecycle.hpp"
#include "UniqueLibs/passwords/passwordUi.hpp"
#include "UniqueLibs/remote/ui/connections.hpp"
#include "UniqueLibs/remote/peer/ui/accept.hpp"
#include <QDir>
#include <QJsonDocument>
#include <QStyleHints>
#include <QTabWidget>
#include "commonLibs/operations/fileOperation.hpp"
#include "fileColorRulesPage.hpp"
#include "permissionDialogs.hpp"
#include <fmwidgets/Banner.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include "UniqueLibs/productFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>
#include <QProgressBar>
#include <QPointer>
#include "commonLibs/columns/valueCache.hpp"
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/WindowChrome.h>
#include <fmwidgets/SettingsWidgets.h>
#include <fmstyle/StyleProps.h>

#include "Components/cmpView.hpp"
#include "cmpPanel.hpp"
#include "panelSet.hpp"
#include "columnProfileSync.hpp"
#include "UniqueLibs/qtitanColumnAdapter.hpp"
#include "UniqueLibs/qtColumnProfileEditor.hpp"
#include "UniqueLibs/columnAutoSelection.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/columnPluginFields.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <QDesktopServices>
#include <QtConcurrent/QtConcurrentRun>
#include "UniqueLibs/builtInFsModel.hpp"

#include "cmnHCUtils.hpp"
#include "Qt/cmnQtUtils.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/solTCPluginMgr.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/qtPluginManagementPage.hpp"

#include "cmnTypeDefs.hpp"

namespace {
// 열 설정에서 '반대 탭'은 고치는 목록의 대상 패널에 보이는 목록이다.
CGridView* OppositeList( const CGridView* List )
{
    const auto* Set = CPanelSet::Owner( List );
    auto*       Panel = Set ? Set->Target( Set->PanelOf( List ) ) : nullptr;
    auto*       View = Panel ? qobject_cast<CGridView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) : nullptr;
    return View == List ? nullptr : View;
}
// Footer status: one line with a leading state dot; the settings file path stays in the tooltip.
class SettingsStatusLabel final : public QLabel {
public:
    explicit SettingsStatusLabel(QWidget* Parent) : QLabel(Parent) { setContentsMargins(16, 0, 0, 0); }
protected:
    void paintEvent(QPaintEvent* Event) override {
        QLabel::paintEvent(Event);
        QPainter Painter(this); Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Qt::NoPen); Painter.setBrush(fm::style::themeColorsFor(this)[fm::style::Token::Ok]);
        Painter.drawEllipse(QPointF(4, height() / 2.0), 4, 4);
    }
};
// 설정 탐색 열. 종이색은 Carbon 시안 .nav — 창 왼쪽 끝부터 바닥 단추 줄까지 종이 바탕 + 오른쪽 1 px 구분선.
class SettingsSidebar final : public QWidget {
public:
    explicit SettingsSidebar(QWidget* Parent) : QWidget(Parent) {
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    }
protected:
    void paintEvent(QPaintEvent*) override {
        const auto& Colors = fm::style::themeColorsFor(this);
        if (!Colors.isPaperFluent()) return;
        QPainter Painter(this);
        Painter.fillRect(rect(), Colors[fm::style::Token::Surface]);
        Painter.fillRect(QRect(width() - 1, 0, 1, height()), Colors[fm::style::Token::Line]);
    }
};
// 도움말 · 설명 글자(시안 .help 12/16 보조 글자 --th = Fg3). 글꼴 크기 · 테마가 바뀌면 다시 맞춘다.
void StyleSettingsHelp(QLabel* Label)
{
    const auto Apply = [Label] {
        Label->setFont(fm::style::pixelFont(QApplication::font(), 12));
        auto Palette = Label->palette();
        const auto Color = fm::style::themeColorsFor(Label)[fm::style::Token::Fg3];
        Palette.setColor(QPalette::Active, QPalette::WindowText, Color);
        Palette.setColor(QPalette::Inactive, QPalette::WindowText, Color);
        Label->setPalette(Palette);
    };
    Label->setProperty("hc.settings.help", true);
    Apply();
    QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Label, Apply);
    QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Label, Apply);
}
// 설정 페이지의 도움말 글자를 찾는다: 카드 안 줄 바꿈 설명 QLabel 중 폼 레이블 · 짝 레이블 · 링크 · 색을 직접 정한
// 상태 글자가 아닌 것. 페이지마다 따로 표시하지 않고 같은 규칙으로 모은다(시안 hc-50-settings-* 의 .help).
void StyleSettingsHelpLabels(QWidget* Page)
{
    // 기본 테마는 Disabled 글자와 활성 도움말이 모두 Fg3이다. 이름과 설명을 같은 농도로 낮춘다.
    const auto ApplyDisabled = [Page] {
        const auto& Colors = fm::style::themeColorsFor(Page);
        auto Color = Colors.toPalette().color(QPalette::Disabled, QPalette::WindowText);
        if (Color == Colors[fm::style::Token::Fg3]) Color.setAlphaF(0.5);
        auto Palette = Page->palette();
        Palette.setColor(QPalette::Disabled, QPalette::WindowText, Color);
        Page->setPalette(Palette);
    };
    ApplyDisabled();
    QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Page, ApplyDisabled);
    for (auto* Label : Page->findChildren<QLabel*>()) {
        if (!Label->wordWrap() || Label->buddy() || Label->property("hc.settings.help").isValid()) continue;
        if (Label->testAttribute(Qt::WA_SetPalette) || !Label->styleSheet().isEmpty() || Label->openExternalLinks()) continue;
        if (Label->text().contains(QLatin1String("<a "))) continue;
        if (qobject_cast<fm::ui::DialogHeader*>(Label->parentWidget())) continue;
        bool InCard = false, FormLabel = false;
        for (auto* Parent = Label->parentWidget(); Parent && Parent != Page; Parent = Parent->parentWidget())
            if (qobject_cast<QGroupBox*>(Parent) || qobject_cast<fm::ui::Card*>(Parent)) { InCard = true; break; }
        if (auto* Form = qobject_cast<QFormLayout*>(Label->parentWidget() ? Label->parentWidget()->layout() : nullptr)) {
            int Row = -1; QFormLayout::ItemRole Role{};
            Form->getWidgetPosition(Label, &Row, &Role);
            FormLabel = Row >= 0 && Role == QFormLayout::LabelRole;
        }
        if (InCard && !FormLabel) StyleSettingsHelp(Label);
    }
}
// 페이지 제목(h2 + 설명)과 내용 사이 24(시안 main gap 24). 페이지마다 머리를 만드는 곳이 달라 같은 규칙으로 맞춘다.
void SpaceSettingsHeader(QWidget* Page)
{
    for (auto* Header : Page->findChildren<fm::ui::DialogHeader*>()) {
        auto* Box = qobject_cast<QBoxLayout*>(Header->parentWidget() ? Header->parentWidget()->layout() : nullptr);
        const int Index = Box ? Box->indexOf(Header) : -1;
        if (Index < 0 || Box->direction() != QBoxLayout::TopToBottom || Header->property("hc.settings.headerSpaced").toBool()) continue;
        Header->setProperty("hc.settings.headerSpaced", true);
        const int Spacing = Box->spacing() < 0 ? Header->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing) : Box->spacing();
        if (Spacing < 24) Box->insertSpacing(Index + 1, 24 - Spacing);
        break;
    }
}
// A labelled switch row: caption at the left edge, switch at the right edge (Paper Fluent board).
QWidget* SwitchRow(QCheckBox* Check, QWidget* Parent)
{
    auto* Row = new QWidget(Parent); auto* Layout = new QHBoxLayout(Row); Layout->setContentsMargins(0, 0, 0, 0);
    auto* Caption = new QLabel(Check->text(), Row); Caption->setBuddy(Check); Caption->setWordWrap(true); Caption->setToolTip(Check->toolTip());
    Check->setAccessibleName(QString(Check->text()).remove('&')); Check->setText({}); fm::style::setSwitch(Check);
    Layout->addWidget(Caption, 1); Layout->addWidget(Check, 0, Qt::AlignRight | Qt::AlignVCenter);
    return Row;
}
}

QMainOpts::QMainOpts( QWidget* parent, Qt::WindowFlags flags, hc::ui::AliasBackend* Backend )
    : QBaseUI( parent, flags )
{
    committedSettings_ = hc::settings::AppSettings().Object();
    hc::settings::AppSettings().BeginEdit();
    connect(this, &QDialog::finished, this, [this] {
        hc::settings::AppSettings().DiscardEdit();
        rememberVisitedPages();
        TyStColorSchemeMgr::GetInstance()->Refresh();
        TyStPlugInMgr::GetInstance()->Refresh(); TyStCommandMgr::GetInstance()->Refresh();
    });
    ui.setupUi( this );
    // Use the same Watercolor chrome as the main window. The legacy .ui frame
    // had no themed painting and a fixed-size literal X close button.
    ui.frmTitleBar->hide();
    setWindowTitle(tr("환경 설정"));
    ui.verticalLayout->setContentsMargins(0, 0, 0, 0);
    auto* Chrome = new fm::ui::WindowChrome(this, this, {false, true});
    Chrome->setObjectName("hc.settings.windowChrome");
    ui.verticalLayout->insertWidget(0, Chrome);
    SetMovableUI(false); SetResizableUI(true); setSizeGripEnabled(true);
    // The legacy display page used 22-pixel combo boxes at absolute positions.
    // Let font metrics drive every row and scroll the page on smaller screens.
    auto* DisplayLayout = new QVBoxLayout(ui.pgDisplay);
    auto* PanelTabs = new QTabWidget(ui.pgDisplay); PanelTabs->setObjectName("hc.settings.filePanelTabs");
    DisplayLayout->addWidget(PanelTabs);
    auto* DisplayScroll = new QScrollArea(PanelTabs); DisplayScroll->setWidgetResizable(true);
    DisplayScroll->setObjectName("hc.settings.filePanelGeneral");
    DisplayScroll->setFrameShape(QFrame::NoFrame); PanelTabs->addTab(DisplayScroll, tr("목록 보기"));
    // Sizes, sorting and folder display move to their own tab so "목록 보기" fits one screen (board Set-02).
    auto* SizeScroll = new QScrollArea(PanelTabs); SizeScroll->setWidgetResizable(true); SizeScroll->setFrameShape(QFrame::NoFrame);
    SizeScroll->setObjectName("hc.settings.filePanelSizes"); PanelTabs->addTab(SizeScroll, tr("크기 · 정렬 · 폴더 표시"));
    auto* SizeBody = new QWidget; auto* SizeRows = new QVBoxLayout(SizeBody); SizeScroll->setWidget(SizeBody); SizeRows->setSpacing(12);
    auto* IconScroll = new QScrollArea(PanelTabs); IconScroll->setWidgetResizable(true);
    IconScroll->setFrameShape(QFrame::NoFrame); PanelTabs->addTab(IconScroll, tr("아이콘"));
    auto* TabScroll = new QScrollArea(PanelTabs); TabScroll->setWidgetResizable(true); TabScroll->setObjectName("hc.settings.filePanelTabPage");
    TabScroll->setFrameShape(QFrame::NoFrame); PanelTabs->addTab(TabScroll, tr("탭"));
    tabSettings_ = new hc::ui::TabSettingsPage; TabScroll->setWidget(tabSettings_);
    connect(tabSettings_, &hc::ui::TabSettingsPage::edited, this, [this] { ui.btnApply->setEnabled(true); });
    auto* SoloScroll = new QScrollArea(PanelTabs); SoloScroll->setWidgetResizable(true); SoloScroll->setObjectName("hc.settings.filePanelSolo");
    SoloScroll->setFrameShape(QFrame::NoFrame); PanelTabs->addTab(SoloScroll, tr("단독 모드"));
    soloSettings_ = new hc::ui::SoloSettingsPage; SoloScroll->setWidget(soloSettings_);
    connect(soloSettings_, &hc::ui::SoloSettingsPage::edited, this, [this] { ui.btnApply->setEnabled(true); });
    connect(soloSettings_, &hc::ui::SoloSettingsPage::keyboardRequested, this, [this] {
        search_->SelectPage(keyboardSettings_);
        if (auto* Filter = keyboardSettings_->findChild<QLineEdit*>("hc.keys.search")) { Filter->setText("hc.panel.toggleSolo"); Filter->setFocus(); }
    });
    auto* IconBody = new QWidget; auto* IconRows = new QVBoxLayout(IconBody); IconScroll->setWidget(IconBody);
    auto* DisplayBody = new QWidget; auto* DisplayRows = new QVBoxLayout(DisplayBody);
    DisplayScroll->setWidget(DisplayBody);
    auto* Icons = new QVBoxLayout(ui.grpIconDisplay);
    for (auto* Choice : {ui.radioButton_7, ui.radioButton_6, ui.radioButton_5, ui.radioButton_4}) Icons->addWidget(Choice);
    iconModes_ = new QButtonGroup(this);
    int IconIndex = 0;
    for (auto* Choice : {ui.radioButton_7, ui.radioButton_6, ui.radioButton_5, ui.radioButton_4}) iconModes_->addButton(Choice, IconIndex++);
    ui.radioButton_7->setText(tr("모든 연결된 파일 + EXE/LNK (느림)"));
    directoryStyles_ = new QButtonGroup(this);
    int DirectoryIndex = 0;
    for (auto* Choice : {ui.radioButton, ui.radioButton_2, ui.radioButton_3}) directoryStyles_->addButton(Choice, DirectoryIndex++);
    IconRows->addWidget(ui.grpIconDisplay);
    auto* ShellOptions = new QGroupBox(tr("Windows 탐색기 아이콘"), IconBody);
    auto* ShellRows = new QVBoxLayout(ShellOptions);
    specialFolderIcons_ = new QCheckBox(tr("특별한 폴더용 아이콘 보기: 파일 시스템 (예: 휴지통)(&W)"), ShellOptions);
    specialFolderIcons_->setObjectName("hc.settings.specialFolderIcons");
    virtualFolderIcons_ = new QCheckBox(tr("특별한 폴더용 아이콘 보기: 가상 폴더 (예: 네트워크)(&V)"), ShellOptions);
    virtualFolderIcons_->setObjectName("hc.settings.virtualFolderIcons");
    explorerDefaultIcons_ = new QCheckBox(tr("탐색기의 기본 폴더/파일 아이콘 보기(&F)"), ShellOptions);
    explorerDefaultIcons_->setObjectName("hc.settings.explorerDefaultIcons");
    iconOverlays_ = new QCheckBox(tr("아이콘 오버레이 보기 (예: 바로 가기의 화살표)(&C)"), ShellOptions);
    iconOverlays_->setObjectName("hc.settings.iconOverlays");
    for (auto* Check : {specialFolderIcons_, virtualFolderIcons_, explorerDefaultIcons_, iconOverlays_}) ShellRows->addWidget(Check);
    specialFolderIcons_->setToolTip(tr("Windows에 등록된 폴더별 아이콘과 desktop.ini 사용자 지정 아이콘을 표시합니다."));
    explorerDefaultIcons_->setToolTip(tr("일반 폴더와 파일에 Windows 기본 아이콘을 사용합니다. 끄면 현재 UI 스타일의 기본 아이콘을 사용합니다."));
    IconRows->addWidget(ShellOptions); IconRows->addStretch();
    connect(iconModes_, &QButtonGroup::idToggled, this, [this, ShellOptions](int, bool) {
        const bool Enabled = iconModes_->checkedId() != 3;
        ShellOptions->setEnabled(Enabled);
    });
    auto* SizeCard = new QGroupBox(tr("크기 표시"), SizeBody); auto* Sizes = new QFormLayout(SizeCard); Sizes->setContentsMargins(14, 12, 14, 14);
    Sizes->addRow(ui.lblHeaderSizeDisplay, ui.cbxHeaderSizeDisplay);
    Sizes->addRow(ui.lblFooterSizeDisplay, ui.cbxFooterSizeDisplay); SizeRows->addWidget(SizeCard);
    auto* SortCard = new QGroupBox(ui.lblSortMethod->text(), SizeBody); auto* SortRows = new QVBoxLayout(SortCard); SortRows->setContentsMargins(14, 12, 14, 14);
    ui.lblSortMethod->hide();
    for (auto* Choice : {ui.chkSortCaseSensitive, ui.chkSortLocaleAware, ui.chkSortNumericAware}) SortRows->addWidget(Choice);
    SizeRows->addWidget(SortCard);
    auto* DirectoryCard = new QGroupBox(ui.lblDirectory->text(), SizeBody); auto* DirectoryRows = new QVBoxLayout(DirectoryCard); DirectoryRows->setContentsMargins(14, 12, 14, 14);
    ui.lblDirectory->hide();
    for (auto* Choice : {ui.radioButton, ui.radioButton_2, ui.radioButton_3}) DirectoryRows->addWidget(Choice);
    SizeRows->addWidget(DirectoryCard);
    // Design 6.6: how far column field conditions reach on network locations.
    auto* FieldCard = new QGroupBox(tr("느린 필드 조건"), SizeBody); FieldCard->setObjectName("hc.settings.fieldConditionsCard");
    auto* FieldRows = new QFormLayout(FieldCard); FieldRows->setContentsMargins(14, 12, 14, 14); FieldRows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    networkFieldConditions_ = new QComboBox(FieldCard); networkFieldConditions_->setObjectName("hc.settings.networkFieldConditions");
    networkFieldConditions_->addItem(tr("계산 안 함"), "off"); networkFieldConditions_->addItem(tr("내장 필드만"), "builtIn"); networkFieldConditions_->addItem(tr("내장·플러그인 필드"), "all");
    FieldRows->addRow(tr("네트워크 위치에서 계산(&N)"), networkFieldConditions_);
    auto* FieldHelp = new QLabel(tr("파일 그룹 색상과 항목 선택의 필드 조건(ADS, 이미지, 버전, 링크, 플러그인 필드 등)에 적용합니다. "
        "네트워크 위치는 파일마다 왕복이 생겨 느리고, 플러그인 필드는 파일 내용을 읽을 수 있습니다. "
        "계산하지 않는 필드는 지원 안 함으로 보고 조건에 일치하지 않습니다. 열 값 표시는 이 설정과 무관합니다.\n조회 열 정렬의 값 모으기에도 적용합니다."), FieldCard);
    FieldHelp->setWordWrap(true); FieldRows->addRow(FieldHelp);
    SizeRows->addWidget(FieldCard);
    // 설계 261110 9.1절: 오른쪽 클릭이 여는 메뉴. Shift+오른쪽 클릭은 반대 메뉴를 연다.
    auto* MenuCard = new QGroupBox(tr("문맥 메뉴"), SizeBody); MenuCard->setObjectName("hc.settings.contextMenuCard");
    auto* MenuRows = new QFormLayout(MenuCard); MenuRows->setContentsMargins(14, 12, 14, 14); MenuRows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rightClickMenu_ = new QComboBox(MenuCard); rightClickMenu_->setObjectName("hc.settings.rightClickMenu");
    rightClickMenu_->addItem(tr("HyperCommander 문맥 메뉴"), "hc"); rightClickMenu_->addItem(tr("Windows 탐색기 메뉴"), "shell");
    MenuRows->addRow(tr("오른쪽 클릭(&R)"), rightClickMenu_);
    auto* MenuHelp = new QLabel(tr("Shift+오른쪽 클릭은 다른 메뉴를 엽니다. 메뉴 키 · Shift+F10은 키보드 설정의 '문맥 메뉴' 명령을 따르고, "
        "Shift+Enter는 탐색기 메뉴를 엽니다. 문맥 메뉴에 사용자 항목을 더하려면 '문맥 메뉴 파일 열기' 명령으로 contextMenu.json을 편집하세요."), MenuCard);
    MenuHelp->setWordWrap(true); MenuRows->addRow(MenuHelp);
    SizeRows->addWidget(MenuCard);
    ui.widget_4->hide();
    SizeRows->addStretch(); DisplayRows->addStretch();
    // 목록에 스타일시트를 걸었다 지우면 Qt가 처음 글꼴을 계속 대리자에 넘긴다.
    // 행 간격은 SettingsDelegate에 맡기고 여기서는 테마 팔레트만 갱신한다.
    const auto RefreshCategories = [this] {
        const auto Palette = fm::style::ThemeManager::instance().colors().toPalette();
        ui.lstOptCate->setPalette(Palette); ui.lstOptCate->viewport()->setPalette(Palette);
    };
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, RefreshCategories);
    RefreshCategories();
    for (auto* Frame : {ui.frmTitleBar, ui.frmFooter}) {
        Frame->setFrameShape(QFrame::NoFrame);
        Frame->setMinimumHeight(0); Frame->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    for (auto* Combo : {ui.cbxHeaderSizeDisplay, ui.cbxFooterSizeDisplay})
        Combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    for (auto* Child : ui.pgPluginManage->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) Child->hide();
    if (auto* Old = ui.pgPluginManage->layout()) { while (auto* Item = Old->takeAt(0)) delete Item; delete Old; }
    auto* PluginLayout = new QVBoxLayout(ui.pgPluginManage); PluginLayout->setContentsMargins(0, 0, 0, 0);
    pluginManagement_ = new QPluginManagementPage(ui.pgPluginManage); PluginLayout->addWidget(pluginManagement_);

    initialize();
    initializeDesignPages(Backend);
    // 숨은 페이지의 최소 크기가 화면을 넘어도 현재 페이지와 탐색 목록 안에서 스크롤한다.
    // 테마 등 가로 분할 페이지의 기존 최소 폭은 화면이 허용하는 범위에서 유지한다.
    // 스크롤 영역 안의 워크스페이스 페이지는 최소 폭에 잡히지 않으므로 두 열이 잘리지 않을 폭을 따로 넣는다.
    const auto PageMargins = findChild<QWidget*>("hc.settings.workspaces")->layout()->contentsMargins();
    const int WorkspaceWidth = PageMargins.left() + workspaceSettings_->minimumSizeHint().width()
        + style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this) + PageMargins.right();
    const int MinimumWidth = minimumSizeHint().width() + qMax(0, WorkspaceWidth - ui.stkOpts->minimumSizeHint().width());
    ui.stkOpts->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    setMinimumWidth(qMin(MinimumWidth, screen()->availableGeometry().width() - 24));
    ui.lstOptCate->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
    ui.verticalLayout->setStretchFactor(ui.frmContent, 1);
    layout()->activate();
    resize(QSize(1200, 840).boundedTo(screen()->availableGeometry().size() - QSize(24, 48)));

    QTimer::singleShot(0, this, [this] {
        LoadSettings(); layout()->activate();
        // Windows가 사용자 정의 제목 표시줄에 더하는 프레임 여백도 작업 영역 안에 남긴다.
        const auto Bounds = screen()->availableGeometry().adjusted(8, 8, -16, -40);
        // 기본 크기에서는 탐색 행을 모두 표시하고 그보다 좁은 화면에서만 스크롤을 허용한다.
        ui.lstOptCate->doItemsLayout();
        const int Extra = ui.lstOptCate->verticalScrollBar()->maximum();
        const auto Size = QSize(1200, qMax(840, height() + Extra)).boundedTo(Bounds.size());
        const auto Left = qBound(Bounds.left(), x(), Bounds.right() + 1 - Size.width());
        const auto Top = qBound(Bounds.top(), y(), Bounds.bottom() + 1 - Size.height());
        setGeometry(QRect(QPoint(Left, Top), Size));
    });
}

QMainOpts::~QMainOpts()
{
    if (hc::settings::AppSettings().Editing()) {
        hc::settings::AppSettings().DiscardEdit();
        rememberVisitedPages();
        TyStColorSchemeMgr::GetInstance()->Refresh();
        TyStPlugInMgr::GetInstance()->Refresh(); TyStCommandMgr::GetInstance()->Refresh();
    }
}

// 방문 표식은 설정 초안과 분리한다. 취소할 때도 열어 본 페이지를 기억한다.
void QMainOpts::rememberVisitedPages()
{
    if (visitedPages_.isEmpty()) return;
    auto& Settings = hc::settings::AppSettings();
    auto General = Settings.Read(hc::settings::Section::General).toObject();
    auto Seen = General["settingsPageNotices"].toArray();
    for (const auto& Key : visitedPages_)
        if (!Seen.contains(Key)) Seen.append(Key);
    General["settingsPageNotices"] = Seen;
    if (!Settings.Put(hc::settings::Section::General, General)) Settings.Reload();
    visitedPages_.clear();
}

void QMainOpts::LoadSettings()
{
    aliases_->Reload();
    if (auto* Startup = findChild<QComboBox*>("hc.settings.fileIndex.startup"))
        Startup->setCurrentIndex(Startup->findData(int(hc::index::UserStartupMode())));
    if (auto* Engine = findChild<QComboBox*>("hc.settings.fileIndex.engine")) {
        const auto Search = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["search"].toObject();
        indexOptions_->LoadSearch(Search);
        Engine->setCurrentIndex(std::max(0, Engine->findData(hc::index::SearchEngine(Search))));
    }
    int Value = 0;
    const auto StColorSchemeMgr = TyStColorSchemeMgr::GetInstance();
    if (fileColors_) {
        const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
        fileColors_->Load(Options["fileColorRules"].toObject());
        if (columnEditor_) columnEditor_->SetAutoColors(fileColors_->Document());
        if (auto* Allow=findChild<QCheckBox*>("hc.permissions.allow")) Allow->setChecked(Options["allowElevation"].toBool(hc::defaults::DefaultValue("options/allowElevation").toBool()));
        defaultConflict_->setCurrentIndex(qMax(0, QStringList{"ask", "replace", "skip"}.indexOf(Options["fileConflict"].toString(hc::defaults::DefaultValue("options/fileConflict").toString()))));
        findChild<QCheckBox*>("hc.settings.renameInDialog")->setChecked(Options["renameInDialog"].toBool(hc::defaults::DefaultValue("options/renameInDialog").toBool()));
        findChild<QCheckBox*>("hc.settings.renameSelectExtension")->setChecked(Options["renameSelectExtension"].toBool(hc::defaults::DefaultValue("options/renameSelectExtension").toBool()));
        findChild<QCheckBox*>("hc.settings.renameOnSlowClick")->setChecked(Options["renameOnSlowClick"].toBool(hc::defaults::DefaultValue("options/renameOnSlowClick").toBool()));
        findChild<QCheckBox*>("hc.settings.folderSizeOnSpace")->setChecked(Options["folderSizeOnSpace"].toBool(hc::defaults::DefaultValue("options/folderSizeOnSpace").toBool()));
        findChild<QCheckBox*>("hc.settings.folderSizeBeforeOperations")->setChecked(Options["folderSizeBeforeOperations"].toBool(hc::defaults::DefaultValue("options/folderSizeBeforeOperations").toBool()));
        findChild<QCheckBox*>("hc.settings.folderSizeUseEverything")->setChecked(Options["folderSizeUseEverything"].toBool(hc::defaults::DefaultValue("options/folderSizeUseEverything").toBool()));
        findChild<QComboBox*>("hc.settings.folderSizeMode")->setCurrentIndex(qMax(0, QStringList{"manual", "local", "all", "everything"}.indexOf(Options["folderSizeMode"].toString(hc::defaults::DefaultValue("options/folderSizeMode").toString()))));
        defaultMetadata_->setChecked(Options["copyMetadata"].toBool(hc::defaults::DefaultValue("options/copyMetadata").toBool())); defaultVerify_->setChecked(Options["copyVerify"].toBool(hc::defaults::DefaultValue("options/copyVerify").toBool()));
        defaultAcl_->setChecked(Options["copyAcl"].toBool(hc::defaults::DefaultValue("options/copyAcl").toBool())); defaultStreams_->setChecked(Options["copyStreams"].toBool(hc::defaults::DefaultValue("options/copyStreams").toBool()));
        findChild<QCheckBox*>("hc.settings.delayedFileWrites")->setChecked(Options["delayedFileWrites"].toBool(hc::defaults::DefaultValue("options/delayedFileWrites").toBool()));
        findChild<QCheckBox*>("hc.settings.serverSideCopy")->setChecked(Options["serverSideCopy"].toBool(hc::defaults::DefaultValue("options/serverSideCopy").toBool()));
        defaultPattern_->setText(Options["copyPattern"].toString(hc::defaults::DefaultValue("options/copyPattern").toString())); defaultSpeed_->setValue(Options["copySpeedMiB"].toInt(hc::defaults::DefaultValue("options/copySpeedMiB").toInt()));
        defaultDetailed_->setChecked(Options["jobDetailed"].toBool(hc::defaults::DefaultValue("options/jobDetailed").toBool())); defaultClose_->setChecked(Options["jobCloseOnSuccess"].toBool(hc::defaults::DefaultValue("options/jobCloseOnSuccess").toBool()));
        auto* GraphAxis = findChild<QComboBox*>("hc.settings.jobGraphAxis");
        GraphAxis->setCurrentIndex(qMax(0, GraphAxis->findData(Options["jobGraphAxis"].toString())));
        findChild<QCheckBox*>("hc.settings.recycleDefault")->setChecked(Options["deleteToRecycle"].toBool(hc::defaults::DefaultValue("options/deleteToRecycle").toBool()));
        findChild<QCheckBox*>("hc.settings.recycleView")->setChecked(Options["recycleView"].toBool(hc::defaults::DefaultValue("options/recycleView").toBool()));
        findChild<QCheckBox*>("hc.settings.recycleLocationMenu")->setChecked(Options["recycleLocationMenu"].toBool(hc::defaults::DefaultValue("options/recycleLocationMenu").toBool()));
        for (const auto& [Name, Key] : {std::pair{"hc.settings.recycleFavorite", "recycleFavorite"}, std::pair{"hc.settings.recycleConflict", "recycleConflict"}}) {
            auto* Box = findChild<QComboBox*>(Name);
            Box->setCurrentIndex(qMax(0, Box->findData(Options[Key].toString(hc::defaults::DefaultValue(QStringLiteral("options/") + Key).toString()))));
        }
        const auto Companions = Options["companions"].toObject(hc::defaults::DefaultValue("options/companions").toObject());
        for (const auto& Key : QStringList{"copy","move","rename","delete"})
            findChild<QCheckBox*>("hc.settings.companions."+Key)->setChecked(Companions[Key].toBool(true));
        const auto Groups = Companions["groups"].toArray({"photoEdit","subtitle","lyrics"});
        for (const auto& Key : QStringList{"photoEdit","subtitle","lyrics","cue","rawJpeg"})
            findChild<QCheckBox*>("hc.settings.companions."+Key)->setChecked(Groups.contains(Key));
        for (const auto& Key : QStringList{"match","shared"}) {
            auto* Choice = findChild<QComboBox*>("hc.settings.companions."+Key);
            Choice->setCurrentIndex(qMax(0,Choice->findData(Companions[Key].toString())));
        }
        auto* Custom = findChild<QLineEdit*>("hc.settings.companions.custom");
        Custom->setText(Companions["custom"].toVariant().toStringList().join(", "));
        Custom->setVisible(!Custom->text().isEmpty());
        findChild<QCheckBox*>("hc.settings.deleteWhileListing")->setChecked(Options["deleteWhileListing"].toBool(hc::defaults::DefaultValue("options/deleteWhileListing").toBool()));
        findChild<QComboBox*>("hc.settings.jobNotification")->setCurrentIndex(qMax(0, QStringList{"none", "status", "attention", "sound"}.indexOf(Options["jobNotification"].toString(hc::defaults::DefaultValue("options/jobNotification").toString()))));
        findChild<QComboBox*>("hc.settings.queueOrder")->setCurrentIndex(Options["queueInsertion"] == "first" ? 1 : 0);
        findChild<QSpinBox*>("hc.settings.jobConcurrency")->setValue(Options["jobConcurrency"].toInt(hc::defaults::DefaultValue("options/jobConcurrency").toInt()));
        findChild<QComboBox*>("hc.settings.jobManagerAutoSize")->setCurrentIndex(
            Options["jobManagerAutoSize"].toBool(hc::defaults::DefaultValue("options/jobManagerAutoSize").toBool()) ? 0 : 1);
        for (const auto* Key : {"columnValueCacheMinutes", "columnValueCacheMaxMB", "columnSortApplyMs"}) {
            auto* Combo = findChild<QComboBox*>("hc.settings." + QString::fromLatin1(Key));
            const int Default = hc::defaults::DefaultValue("options/" + QString::fromLatin1(Key)).toInt();
            const int At = Combo->findData(Options[Key].toInt(Default));
            Combo->setCurrentIndex(At >= 0 ? At : Combo->findData(Default));
        }
        findChild<QCheckBox*>("hc.settings.enableJobRecovery")->setChecked(Options["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()));
        findChild<QCheckBox*>("hc.settings.saveJobProgress")->setEnabled(Options["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()));
        findChild<QCheckBox*>("hc.settings.saveJobProgress")->setChecked(Options["saveJobProgress"].toBool(hc::defaults::DefaultValue("options/saveJobProgress").toBool()));
        findChild<QCheckBox*>("hc.settings.showJobDetails")->setChecked(Options["showJobDetails"].toBool(hc::defaults::DefaultValue("options/showJobDetails").toBool()));
        findChild<QCheckBox*>("hc.settings.verifyPackagesOnOpen")->setChecked(Options["verifyPackagesOnOpen"].toBool());
    }


    Value = hc::settings::AppSettings().SizeStyle(true);
    if( Value > HC_SIZE_STYLE_BKM )
        Value = HC_SIZE_STYLE_BYTES;
    ui.cbxHeaderSizeDisplay->setCurrentIndex( Value );

    Value = hc::settings::AppSettings().SizeStyle(false);
    if( Value > HC_SIZE_STYLE_BKM )
        Value = HC_SIZE_STYLE_BYTES;
    ui.cbxFooterSizeDisplay->setCurrentIndex( Value );


    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    const auto Tags = General["tags"].toObject();
    findChild<hc::tag::TagSettingsPage*>()->Load(Tags);
    findChild<hc::comic::ComicSettingsPage*>()->Load(hc::comic::ComicSettings::From(General["comic"].toObject()));
    auto* EnableTags = findChild<QCheckBox*>("hc.settings.tags.enabled");
    EnableTags->setEnabled(Tags["version"].toInt() == 1);
    EnableTags->setToolTip(EnableTags->isEnabled() ? QString{} : tr("다른 버전의 태그 설정을 보존합니다."));
    EnableTags->setChecked(hc::meta::TagsEnabled(Tags));
    const auto Cache = Tags["cache"].toObject();
    findChild<QCheckBox*>("hc.settings.tags.artwork256")->setChecked(Cache["artwork256"].toBool());
    for (const auto* Key : {"missingDays", "offlineVolumeDays", "maxBytes"}) {
        auto* Combo = findChild<QComboBox*>("hc.settings.tags." + QString::fromLatin1(Key));
        const auto Value = Cache[Key].toInteger();
        int Index = Combo->findData(Value);
        if (Index < 0 && EnableTags->isEnabled() && QString::fromLatin1(Key) == "maxBytes") {
            Combo->addItem(QLocale().formattedDataSize(Value),Value);
            Index = Combo->count() - 1;
        }
        Combo->setCurrentIndex(Index);
    }
    findChild<QPushButton*>("hc.settings.tags.clear")->setChecked(false);
    soloSettings_->Load(General);
    tabSettings_->Load(General);
    workspaceSettings_->Load(General);
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Workspaces()) {
        workspaceSettings_->SetCreateOptions(Bridge->Workspaces()->Options());
        workspaceSettings_->SetWorkspaces(Bridge->Workspaces()->Setups());
        workspaceSettings_->SetDraftCount(Bridge->Workspaces()->DraftCount());
    }
    books_->Applied();
    gitSettings_->Load(General);
    const auto Panel = General.value("filePanel").toObject();
    const auto Presentation = hc::ui::ReadFilePanelSettings(Panel);
    filePanelSupported_ = !Panel.contains("version") || Panel.value("version") == QJsonValue(1);
    listCard_->setEnabled(filePanelSupported_);
    if (!filePanelSupported_) listCard_->setToolTip(tr("다른 버전의 파일 패널 설정을 보존합니다."));
    listDefault_->setCurrentIndex(QStringList{"one-line", "two-line", "auto", "thumbnails"}.indexOf(Presentation.mode_));
    listNameBelow_->setChecked(Presentation.appearance_.nameBelow);
    oneLineSeparator_->setCurrentIndex(int(Presentation.appearance_.oneLineSeparator));
    twoLineSeparator_->setCurrentIndex(int(Presentation.appearance_.twoLineSeparator));
    listDensity_->setCurrentIndex(int(Presentation.appearance_.density));
    listElide_->setCurrentIndex(int(Presentation.appearance_.nameElide));
    networkFieldConditions_->setCurrentIndex(std::max(0, networkFieldConditions_->findData(Panel.value("networkFieldConditions")
        .toString(hc::defaults::DefaultValue("general/filePanel/networkFieldConditions").toString()))));
    networkFieldConditions_->setEnabled(filePanelSupported_);
    rightClickMenu_->setCurrentIndex(std::max(0, rightClickMenu_->findData(Panel.value("rightClickMenu")
        .toString(hc::defaults::DefaultValue("general/filePanel/rightClickMenu").toString()))));
    rightClickMenu_->setEnabled(filePanelSupported_);
    listAutoWidth_->setValue(Presentation.appearance_.autoWidth);
    listAutoPercent_->setValue(Presentation.appearance_.autoPercent);
    resetListModeDraft_ = false;
    iconModes_->button(qMax(0, QStringList{"all", "associated", "standard", "none"}.indexOf(General["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString()))))->setChecked(true);
    directoryStyles_->button(qMax(0, QStringList{"plain", "brackets", "suffix"}.indexOf(General["directoryStyle"].toString(hc::defaults::DefaultValue("general/directoryStyle").toString()))))->setChecked(true);
    specialFolderIcons_->setChecked(General["specialFolderIcons"].toBool(hc::defaults::DefaultValue("general/specialFolderIcons").toBool()));
    virtualFolderIcons_->setChecked(General["virtualFolderIcons"].toBool(hc::defaults::DefaultValue("general/virtualFolderIcons").toBool()));
    explorerDefaultIcons_->setChecked(General["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool()));
    iconOverlays_->setChecked(General["iconOverlays"].toBool(hc::defaults::DefaultValue("general/iconOverlays").toBool()));
    ui.chkSortCaseSensitive->setChecked(General["sortCaseSensitive"].toBool(hc::defaults::DefaultValue("general/sortCaseSensitive").toBool()));
    ui.chkSortLocaleAware->setChecked(General["sortLocaleAware"].toBool(hc::defaults::DefaultValue("general/sortLocaleAware").toBool()));
    ui.chkSortNumericAware->setChecked(General["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool()));
    focusPreviousDirectory_->setChecked(General["focusPreviousDirectory"].toBool(hc::defaults::DefaultValue("general/focusPreviousDirectory").toBool()));
    const auto QuickFind = hc::quickfind::Settings::FromJson(General["quickFind"].toObject()).ToJson();
    for (auto It = QuickFind.begin(); It != QuickFind.end(); ++It) {
        const auto Name = "hc.navigation.quickFind." + It.key();
        if (auto* Check = findChild<QCheckBox*>(Name)) Check->setChecked(It.value().toBool());
        else if (auto* Choice = findChild<QComboBox*>(Name)) Choice->setCurrentIndex(Choice->findData(It.value().toString()));
        else if (auto* Interval = findChild<QSpinBox*>(Name)) Interval->setValue(It.value().toInt());
    }
    const auto Refresh = hc::refresh::Settings::FromJson(General["refresh"].toObject()).ToJson();
    for (auto It = Refresh.begin(); It != Refresh.end(); ++It) {
        const auto Name = "hc.navigation.refresh." + It.key();
        if (auto* Check = findChild<QCheckBox*>(Name)) Check->setChecked(It.value().toBool());
        else if (auto* Seconds = findChild<QSpinBox*>(Name)) Seconds->setValue(It.value().toInt());
        else if (auto* Text = findChild<QLineEdit*>(Name)) Text->setText(It.value().toString());
    }
    StColorSchemeMgr->Refresh();

    loadDisplayAppearance(StColorSchemeMgr->Current());
    thumbnailSettings_->Load(General.value("thumbnails").toObject());
    processServiceSettings_->Load(General.value("processService").toObject());
    videoSettings_->Load(General.value("videoPlayer").toObject());
    audioSettings_->Load(General.value("audioPreview").toObject(),
        hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject().value("audioOpenInternally").toBool(hc::defaults::DefaultValue("options/audioOpenInternally").toBool()));
    const auto Appearance = hc::settings::AppSettings().Read(hc::settings::Section::Appearance).toObject();
    themeSettings_->LoadLibrary(Appearance["watercolorPresets"].toObject());
    themeSettings_->Load(Appearance["watercolorTheme"].toObject());
    if (auto* Theme = findChild<QComboBox*>("hc.settings.theme")) { const QSignalBlocker Block(Theme); const int Mode = General["themeMode"] == "system" ? 2 : StColorSchemeMgr->Current().IsDarkMode ? 1 : 0; Theme->setCurrentIndex(Mode); if (auto* Card = findChild<fm::ui::ThemeModeCard*>("hc.settings.themeCard" + QString::number(Mode))) Card->setChecked(true); }
    findChild<fm::ui::AccentPicker*>("hc.settings.accent")->setEnabled(themeSettings_->isEnabled());
    findChild<QCheckBox*>("hc.settings.systemAccent")->setEnabled(themeSettings_->isEnabled());
    findChild<fm::ui::AccentPicker*>("hc.settings.accent")->setCurrent(themeSettings_->Scheme().seeds.accent);
    { const QSignalBlocker Block(findChild<QCheckBox*>("hc.settings.systemAccent")); findChild<QCheckBox*>("hc.settings.systemAccent")->setChecked(themeSettings_->Scheme().seeds.useSystemAccent); }
    findChild<QCheckBox*>("hc.settings.darkTitle")->setChecked(General["darkTitleBar"].toBool(hc::defaults::DefaultValue("general/darkTitleBar").toBool()));
    findChild<QCheckBox*>("hc.settings.showMainToolbar")->setChecked(General["showMainToolbar"].toBool(hc::defaults::DefaultValue("general/showMainToolbar").toBool()));
    findChild<QCheckBox*>("hc.settings.showCommandLine")->setChecked(General["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
    findChild<QCheckBox*>("hc.settings.showFunctionBar")->setChecked(General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
    findChild<QComboBox*>("hc.settings.startup")->setCurrentIndex(General["restoreWorkspace"].toBool(hc::defaults::DefaultValue("general/restoreWorkspace").toBool()) ? 0 : 1);
    findChild<QCheckBox*>("hc.settings.singleInstance")->setChecked(General["singleInstance"].toBool(hc::defaults::DefaultValue("general/singleInstance").toBool()));
    findChild<QCheckBox*>("hc.settings.closeToTray")->setChecked(General["closeToTray"].toBool(hc::defaults::DefaultValue("general/closeToTray").toBool()));
    findChild<QCheckBox*>("hc.settings.startHyperSearch")->setChecked(General["startHyperSearch"].toBool(hc::defaults::DefaultValue("general/startHyperSearch").toBool()));
    auto* UpdateInterval = findChild<QComboBox*>("hc.settings.updateCheckInterval");
    UpdateInterval->setCurrentIndex(UpdateInterval->findData(hc::settings::UpdateCheckIntervalDays(General["update"].toObject())));
    fontSettings_->Load(Appearance["fonts"].toObject(), General);


    RefreshPluginList();
    TyStCommandMgr::GetInstance()->Refresh();
    if (keyboardSettings_) keyboardSettings_->Load();
    connections_->Load(hc::settings::AppSettings().Read(hc::settings::Section::Connections).toObject());
    if (passwordSettings_) passwordSettings_->Load();
    themeModeEdited_ = false;
}

void QMainOpts::SetListView(CGridView* View)
{
    listView_ = View;
    useListDefault_->setEnabled(View != nullptr);
    listScope_->setText(View ? tr("기본값은 이를 따르는 탭과 새 탭에 적용합니다. 현재 탭: %1")
        .arg(View->ListModeOverride() == "inherit" ? tr("설정 기본값 따름") : View->ListMode()) :
        tr("기본값은 이를 따르는 탭과 새 탭에 적용합니다. 패널 버튼에서 선택한 보기는 탭별로 유지합니다."));
    const auto* Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    columnEditor_->SetCurrentLocation(Model ? Model->GetCurrentPathWithRoot() : QString{});
    QStringList Selected = View ? View->CaptureSelection() : QStringList{};
    if (Selected.isEmpty() && View && !View->CaptureFocus().isEmpty()) Selected.append(View->CaptureFocus());
    columnEditor_->SetSamples(Model ? Model->ColumnSamples() : QVector<hc::columns::PreviewSample>{}, Model && !Selected.isEmpty() ? Model->ColumnSamples(Selected) : QVector<hc::columns::PreviewSample>{});
    // The colour rules preview samples the same panel (layout plan L4).
    if (fileColors_) fileColors_->SetSamples(Model ? Model->FileRuleSamples() : QVector<hc::settings::FileRuleSample>{},
        Model && !Selected.isEmpty() ? Model->FileRuleSamples(Selected) : QVector<hc::settings::FileRuleSample>{},
        Model ? QDir::toNativeSeparators(Model->GetCurrentPathWithRoot()) : QString{});
    // Follow the preview pane by default; an explicit simulated width remains
    // available in its options without inheriting the live panel's full width.
    columnEditor_->SetPreviewWidth(0);
    columnEditor_->SetContextFields(Model ? Model->AvailableColumns() : QVector<hc::columns::FieldDefinition>{});
    // 평면 보기 중인 탭은 평면 세트로 합성한 열을 보이므로, 일반 세트 편집은 평면을 시작한 탭의 세트로 한다.
    const auto Flat = View ? View->ActiveFlatProfile() : std::optional<hc::columns::FlatProfile>{};
    columnEditor_->Load(View ? (Flat ? View->FlatOriginProfile() : View->ColumnProfile()) : hc::columns::DefaultProfile(),
        hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject()["ColumnsV2/Profiles"].toObject(),
        View && View->ColumnWidths()->Writable());
    columnEditor_->LoadAutoSelection(hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject()[hc::columns::AutoSelectionKey].toObject(),
        fileColors_->Document(), View ? View->AutomaticColumns() : true);
    const auto ColumnsSection = hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject();
    columnEditor_->LoadFlat(ColumnsSection[hc::columns::FlatProfilesKey].toObject(),
        ColumnsSection[hc::columns::FlatSelectionKey].isObject() ? ColumnsSection[hc::columns::FlatSelectionKey].toObject() : hc::columns::DefaultFlatSelection());
    if (Flat) columnEditor_->SelectFlatProfile(Flat->id_);
    if (const auto* Set = CPanelSet::Owner(View)) {
        // 자리 이름은 '패널'을 떼고 괄호 안에 쓴다.
        const auto Label = [Set](const CmpPanel* Panel) {
            const auto Name = Set->DisplayName(Panel);
            return Panel->Name().isEmpty() && Name.endsWith(QStringLiteral(" 패널")) ? Name.chopped(3) : Name;
        };
        const auto* Here = Set->PanelOf(View);
        const auto* Other = Set->Target(Here);
        columnEditor_->SetPanes(Label(Here), Other ? Label(Other) : tr("없음"));
    }
    else columnEditor_->SetPanes(tr("왼쪽"), tr("오른쪽"));
    emit columnEditor_->ProfileSelected();
}

void QMainOpts::ShowTagServices()
{
    auto* Page=findChild<QWidget*>("hc.settings.tags.page");
    if (!Page) return;
    search_->SelectPage(Page);
    if (auto* Tabs=Page->findChild<hc::tag::TagSettingsPage*>()) Tabs->setCurrentIndex(3);
}

void QMainOpts::ShowComicSettings()
{
    auto* Page=findChild<QWidget*>("hc.settings.tags.page");
    if (!Page) return;
    search_->SelectPage(Page);
    if (auto* Tabs=Page->findChild<hc::tag::TagSettingsPage*>()) Tabs->ShowComics();
}

void QMainOpts::ShowSearchPage(const QString& Page)
{
    if (Page == "books") search_->SelectPage(books_->Page());
    else if (Page == "git") search_->SelectPage(gitSettings_);
    else if (Page == "workspaces") search_->SelectPage(findChild<QWidget*>("hc.settings.workspaces"));
    else if (Page == "fileIndex") search_->SelectPage(findChild<QWidget*>("hc.settings.fileIndex"));
    else if (Page == "connections") search_->SelectPage(connections_);
    else if (Page == "theme") search_->SelectPage(themeSettings_);
    else if (Page == "tabs") {
        search_->SelectPage(ui.pgDisplay);
        findChild<QTabWidget*>("hc.settings.filePanelTabs")->setCurrentWidget(findChild<QScrollArea*>("hc.settings.filePanelTabPage"));
    }
}

void QMainOpts::ShowListSettingsPage(const QUuid& FlatProfile)
{
    search_->SelectPage(ui.pgCustomColumns);
    if (!FlatProfile.isNull() && columnEditor_) columnEditor_->SelectFlatProfile(FlatProfile);
}

void QMainOpts::ShowPluginSettingsPage(const QString& Binary, bool Review)
{
    search_->SelectPage(ui.pgPluginManage);
    if (!Binary.isEmpty()) pluginManagement_->SelectPlugin(Binary, Review);
}

bool QMainOpts::SaveSettings()
{
    if (gitSettings_->DeferSave(false)) return false;
    if (pluginManagement_ && !pluginManagement_->Validate()) return false;
    // 설정 안의 워크스페이스 관리에서 만든 책장도 같은 적용/취소 경계를 따른다.
    QStringList BookFolders;
    if (workspaceSettings_->IsChanged()) {
        for (const auto& Item : workspaceSettings_->Workspaces())
            if (Item.isNew_ && Item.create_ && Item.create_->kind_ == hc::ui::workspace::Template::Books)
                BookFolders.append(Item.create_->bookFolders_);
    }
    QString BookError;
    if (!books_->Stage(BookFolders, BookError)) {
        search_->SelectPage(books_->Page());
        hc::ui::MessageDialog::warning(this, tr("서적 설정 저장 실패"), BookError);
        return false;
    }
    auto& ProfileStore = hc::settings::AppSettings();
    if (connections_->isEnabled() && !connections_->Draft().isEmpty()
        && connections_->Draft() != ProfileStore.Read(hc::settings::Section::Connections).toObject()) {
        const auto Problem = connections_->FocusInvalid();
        if (!Problem.isEmpty() || !ProfileStore.Put(hc::settings::Section::Connections, connections_->Draft())) {
            search_->SelectPage(connections_);
            hc::ui::MessageDialog::warning(this, tr("연결 관리"), Problem.isEmpty() ? tr("연결 묶음 설정을 확인하세요.") : Problem);
            return false;
        }
    }
    if (indexOptions_) {
        const auto* Engine = findChild<QComboBox*>("hc.settings.fileIndex.engine");
        const auto Search = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["search"].toObject();
        auto EditedSearch = Search;
        indexOptions_->SaveSearch(EditedSearch);
        const auto Quick = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["quickFind"].toObject();
        const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
        const bool HcChanged = EditedSearch != Search || (Engine && Engine->currentData().toString() != hc::index::SearchEngine(Search))
            || findChild<QCheckBox*>("hc.settings.fileIndex.folderSize")->isChecked() != Options["folderSizeUseEverything"].toBool()
            || findChild<QCheckBox*>("hc.settings.fileIndex.korean")->isChecked() != Quick["everythingKorean"].toBool()
            || findChild<QSpinBox*>("hc.settings.fileIndex.interval")->value() != Quick["everythingDisplayIntervalMs"].toInt();
        const auto Problem = indexOptions_->Save(HcChanged);
        if (!Problem.isEmpty()) {
            hc::ui::MessageDialog::warning(this, tr("파일 색인"), Problem);
            return false;
        }
    }
    const auto PreviousSettings = committedSettings_;
    if (menuSettings_ && !menuSettings_->Prepare()) {
        search_->Reveal(menuSettings_->findChild<QLabel*>("hc.menu.status"));
        return false;
    }
    const auto CancelMenu = qScopeGuard([this] { if (menuSettings_) menuSettings_->CancelPrepared(); });
    if (fileColors_ && !fileColors_->Validate()) {
        search_->Reveal(fileColors_->findChild<QLabel*>("hc.rules.error"));
        return false;
    }
    if (!hc::operations::IsValidCopyPattern(defaultPattern_->text().trimmed().toStdString())) {
        defaultCopyError_->setVisible(true);
        search_->Reveal(defaultPattern_);
        return false;
    }
    defaultCopyError_->setVisible(false);
    auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
    Options["fileColorRules"] = fileColors_->Document();
    if (auto* Allow=findChild<QCheckBox*>("hc.permissions.allow")) Options["allowElevation"]=Allow->isChecked();
    Options["fileConflict"] = QStringList{"ask", "replace", "skip"}.value(defaultConflict_->currentIndex(), "ask");
    Options["renameInDialog"] = findChild<QCheckBox*>("hc.settings.renameInDialog")->isChecked();
    Options["renameSelectExtension"] = findChild<QCheckBox*>("hc.settings.renameSelectExtension")->isChecked();
    Options["renameOnSlowClick"] = findChild<QCheckBox*>("hc.settings.renameOnSlowClick")->isChecked();
    Options["audioOpenInternally"] = audioSettings_->OpenInternally();
    for (const auto* Key : {"folderSizeOnSpace", "folderSizeBeforeOperations", "folderSizeUseEverything"})
        Options[Key] = findChild<QCheckBox*>(QString("hc.settings.") + Key)->isChecked();
    Options["folderSizeMode"] = QStringList{"manual", "local", "all", "everything"}.value(findChild<QComboBox*>("hc.settings.folderSizeMode")->currentIndex(), "everything");
    Options["copyMetadata"] = defaultMetadata_->isChecked(); Options["copyVerify"] = defaultVerify_->isChecked();
    Options["copyAcl"] = defaultAcl_->isChecked(); Options["copyStreams"] = defaultStreams_->isChecked();
    Options["delayedFileWrites"] = findChild<QCheckBox*>("hc.settings.delayedFileWrites")->isChecked();
    Options["serverSideCopy"] = findChild<QCheckBox*>("hc.settings.serverSideCopy")->isChecked();
    Options["copyPattern"] = defaultPattern_->text().trimmed(); Options["copySpeedMiB"] = defaultSpeed_->value();
    Options["jobDetailed"] = defaultDetailed_->isChecked(); Options["jobCloseOnSuccess"] = defaultClose_->isChecked();
    Options["jobGraphAxis"] = findChild<QComboBox*>("hc.settings.jobGraphAxis")->currentData().toString();
    Options["deleteToRecycle"] = findChild<QCheckBox*>("hc.settings.recycleDefault")->isChecked();
    Options["recycleView"] = findChild<QCheckBox*>("hc.settings.recycleView")->isChecked();
    Options["recycleLocationMenu"] = findChild<QCheckBox*>("hc.settings.recycleLocationMenu")->isChecked();
    Options["recycleFavorite"] = findChild<QComboBox*>("hc.settings.recycleFavorite")->currentData().toString();
    Options["recycleConflict"] = findChild<QComboBox*>("hc.settings.recycleConflict")->currentData().toString();
    auto Companions = Options["companions"].toObject();
    for (const auto& Key : QStringList{"copy","move","rename","delete"})
        Companions[Key] = findChild<QCheckBox*>("hc.settings.companions."+Key)->isChecked();
    QJsonArray EnabledGroups;
    for (const auto& Key : QStringList{"photoEdit","subtitle","lyrics","cue","rawJpeg"})
        if (findChild<QCheckBox*>("hc.settings.companions."+Key)->isChecked()) EnabledGroups.append(Key);
    Companions["groups"] = EnabledGroups;
    for (const auto& Key : QStringList{"match","shared"})
        Companions[Key] = findChild<QComboBox*>("hc.settings.companions."+Key)->currentData().toString();
    const auto CustomExtensions = findChild<QLineEdit*>("hc.settings.companions.custom")->text().toLower().split(QRegularExpression("[ ,.;]+"),Qt::SkipEmptyParts);
    Companions["custom"] = QJsonArray::fromStringList(CustomExtensions);
    Options["companions"] = Companions;
    Options["deleteWhileListing"] = findChild<QCheckBox*>("hc.settings.deleteWhileListing")->isChecked();
    Options["jobNotification"] = QStringList{"none", "status", "attention", "sound"}.value(findChild<QComboBox*>("hc.settings.jobNotification")->currentIndex(), "attention");
    Options["queueInsertion"] = findChild<QComboBox*>("hc.settings.queueOrder")->currentIndex() == 1 ? "first" : "last";
    Options["jobConcurrency"] = findChild<QSpinBox*>("hc.settings.jobConcurrency")->value();
    Options["jobManagerAutoSize"] = findChild<QComboBox*>("hc.settings.jobManagerAutoSize")->currentIndex() == 0;
    for (const auto* Key : {"columnValueCacheMinutes", "columnValueCacheMaxMB", "columnSortApplyMs"})
        Options[Key] = findChild<QComboBox*>("hc.settings." + QString::fromLatin1(Key))->currentData().toInt();
    Options["enableJobRecovery"] = findChild<QCheckBox*>("hc.settings.enableJobRecovery")->isChecked();
    Options["saveJobProgress"] = findChild<QCheckBox*>("hc.settings.saveJobProgress")->isChecked();
    Options["showJobDetails"] = findChild<QCheckBox*>("hc.settings.showJobDetails")->isChecked();
    Options["verifyPackagesOnOpen"] = findChild<QCheckBox*>("hc.settings.verifyPackagesOnOpen")->isChecked();
    hc::settings::AppSettings().Put(hc::settings::Section::Options, Options);
    const bool ColumnsChanged = listView_ && columnEditor_->Dirty();
    // 평면 폴더 세트는 별도 키에 저장하고, 적용 대상(현재 탭 등)과 무관하게 평면 보기 중인 탭에 다시 적용한다.
    const bool FlatChanged = listView_ && columnEditor_->FlatDirty();
    const bool ColumnsRequested = listView_ && (ColumnsChanged || columnEditor_->TargetsTouched());
    const auto Apply = columnEditor_->Targets();
    QVector<QPointer<CGridView>> Targets; QVector<hc::columns::ViewSnapshot> PreviousViews;
    QHash<QUuid, hc::columns::ColumnProfile> ChangedProfiles;
    auto* Opposite = OppositeList(listView_);
    if (ColumnsRequested) {
        if (Apply.current_) Targets.append(listView_);
        if (Apply.opposite_ && Opposite) Targets.append(Opposite);
        for (const auto& View : Targets) if (View) hc::columns::CaptureView(View, PreviousViews);
    }
    if (ColumnsRequested || FlatChanged) {
        columnEditor_->SetAutoColors(fileColors_->Document());
        if (!columnEditor_->ValidateDraft()) { ShowListSettingsPage(); return false; }
        auto Columns = hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject();
        if (ColumnsChanged) {
            const auto Before = hc::columns::WithBuiltInProfiles(PreviousSettings["columns"].toObject()["ColumnsV2/Profiles"].toObject());
            const auto After = columnEditor_->Library();
            for (auto It = After.begin(); It != After.end(); ++It) if (Before[It.key()] != It.value())
                if (const auto Profile = hc::columns::DecodeProfile(It.value().toObject())) ChangedProfiles.insert(Profile->id_, *Profile);
            Columns["ColumnsV2/Profiles"] = After;
            Columns[hc::columns::AutoSelectionKey] = columnEditor_->AutoSelection();
        }
        if (FlatChanged) { Columns[hc::columns::FlatProfilesKey] = columnEditor_->FlatLibrary(); Columns[hc::columns::FlatSelectionKey] = columnEditor_->FlatSelection(); }
        if (ColumnsRequested && Apply.defaultThis_) Columns["ColumnsV2/Defaults/" + listView_->ColumnWidths()->PaneKey()] = hc::columns::EncodeProfile(columnEditor_->Profile());
        if (ColumnsRequested && Apply.defaultOpposite_ && Opposite) Columns["ColumnsV2/Defaults/" + Opposite->ColumnWidths()->PaneKey()] = hc::columns::EncodeProfile(columnEditor_->Profile());
        hc::settings::AppSettings().Put(hc::settings::Section::Columns, Columns);
    }
    auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    General["sizeInHeader"] = hc::settings::SizeFormats().value(ui.cbxHeaderSizeDisplay->currentIndex(), "bytes");
    General["sizeInFooter"] = hc::settings::SizeFormats().value(ui.cbxFooterSizeDisplay->currentIndex(), "bytes");
    General["iconMode"] = QStringList{"all", "associated", "standard", "none"}.value(iconModes_->checkedId(), "standard");
    General["directoryStyle"] = QStringList{"plain", "brackets", "suffix"}.value(directoryStyles_->checkedId(), "plain");
    General["specialFolderIcons"] = specialFolderIcons_->isChecked();
    General["virtualFolderIcons"] = virtualFolderIcons_->isChecked();
    General["explorerDefaultIcons"] = explorerDefaultIcons_->isChecked();
    General["iconOverlays"] = iconOverlays_->isChecked();
    General["sortCaseSensitive"] = ui.chkSortCaseSensitive->isChecked();
    General["sortLocaleAware"] = ui.chkSortLocaleAware->isChecked();
    General["sortNumericAware"] = ui.chkSortNumericAware->isChecked();
    General["focusPreviousDirectory"] = focusPreviousDirectory_->isChecked();
    auto QuickFind = General["quickFind"].toObject();
    const auto QuickDefaults = hc::quickfind::Settings{}.ToJson();
    for (auto It = QuickDefaults.begin(); It != QuickDefaults.end(); ++It) {
        const auto Name = "hc.navigation.quickFind." + It.key();
        if (auto* Check = findChild<QCheckBox*>(Name)) QuickFind[It.key()] = Check->isChecked();
        else if (auto* Choice = findChild<QComboBox*>(Name)) QuickFind[It.key()] = Choice->currentData().toString();
        else if (auto* Interval = findChild<QSpinBox*>(Name)) QuickFind[It.key()] = Interval->value();
    }
    General["quickFind"] = QuickFind;
    if (const auto* Engine = findChild<QComboBox*>("hc.settings.fileIndex.engine")) {
        auto Search = General["search"].toObject();
        indexOptions_->SaveSearch(Search);
        Search.remove("engine");
        Search["indexEngine"] = Engine->currentData().toString();
        General["search"] = Search;
    }
    auto Refresh = General["refresh"].toObject();
    const auto RefreshDefaults = hc::refresh::Settings{}.ToJson();
    for (auto It = RefreshDefaults.begin(); It != RefreshDefaults.end(); ++It) {
        const auto Name = "hc.navigation.refresh." + It.key();
        if (auto* Check = findChild<QCheckBox*>(Name)) Refresh[It.key()] = Check->isChecked();
        else if (auto* Seconds = findChild<QSpinBox*>(Name)) Refresh[It.key()] = Seconds->value();
        else if (auto* Text = findChild<QLineEdit*>(Name)) Refresh[It.key()] = Text->text().trimmed();
    }
    General["refresh"] = Refresh;
    if (filePanelSupported_) {
        auto Panel = General.value("filePanel").toObject();
        Panel["version"] = 1;
        Panel["defaultMode"] = QStringList{"one-line", "two-line", "auto", "thumbnails"}.value(
            listDefault_->currentIndex(), hc::defaults::FilePanel().value("defaultMode").toString());
        Panel["nameBelow"] = listNameBelow_->isChecked();
        const QStringList Separators{"none", "zebra", "line", "space", "tint"};
        Panel["oneLineSeparator"] = Separators.value(oneLineSeparator_->currentIndex(), "none");
        Panel["twoLineSeparator"] = Separators.value(twoLineSeparator_->currentIndex(), "line");
        Panel["density"] = QStringList{"compact", "normal", "relaxed"}.value(listDensity_->currentIndex(), "normal");
        Panel["nameElide"] = QStringList{"keep-extension", "end", "middle"}.value(listElide_->currentIndex(), "keep-extension");
        Panel["autoWidthDip"] = listAutoWidth_->value(); Panel["autoClippedPercent"] = listAutoPercent_->value();
        Panel["networkFieldConditions"] = networkFieldConditions_->currentData().toString();
        Panel["rightClickMenu"] = rightClickMenu_->currentData().toString();
        General["filePanel"] = Panel;
    }
    soloSettings_->Store(General);
    tabSettings_->Store(General);
    workspaceSettings_->Store(General);
    if (keyboardSettings_ && !keyboardSettings_->SaveFunctions(General)) return false;
    gitSettings_->Store(General);
    if (themeModeEdited_) General["themeMode"] = QStringList{"light", "dark", "system"}.value(findChild<QComboBox*>("hc.settings.theme")->currentIndex(), "light");
    General["darkTitleBar"] = findChild<QCheckBox*>("hc.settings.darkTitle")->isChecked();
    General["showMainToolbar"] = findChild<QCheckBox*>("hc.settings.showMainToolbar")->isChecked();
    General["showCommandLine"] = findChild<QCheckBox*>("hc.settings.showCommandLine")->isChecked();
    General["showFunctionBar"] = findChild<QCheckBox*>("hc.settings.showFunctionBar")->isChecked();
    General["restoreWorkspace"] = findChild<QComboBox*>("hc.settings.startup")->currentIndex() == 0;
    General["singleInstance"] = findChild<QCheckBox*>("hc.settings.singleInstance")->isChecked();
    General["closeToTray"] = findChild<QCheckBox*>("hc.settings.closeToTray")->isChecked();
    General["startHyperSearch"] = findChild<QCheckBox*>("hc.settings.startHyperSearch")->isChecked();
    auto Update = General["update"].toObject();
    const int UpdateDays = findChild<QComboBox*>("hc.settings.updateCheckInterval")->currentData().toInt();
    Update["checkIntervalDays"] = UpdateDays; Update["automaticCheck"] = UpdateDays != 0;
    General["update"] = Update;
    fontSettings_->StoreGeneral(General);
    General["thumbnails"] = thumbnailSettings_->Save();
    General["audioPreview"] = audioSettings_->Save(General.value("audioPreview").toObject());
    General["videoPlayer"] = videoSettings_->Save(General.value("videoPlayer").toObject());
    General["processService"] = processServiceSettings_->Save(General.value("processService").toObject());
    auto Tags = General["tags"].toObject();
    if (Tags["version"].toInt() == 1) {
        Tags["enabled"] = findChild<QCheckBox*>("hc.settings.tags.enabled")->isChecked();
        auto Cache = Tags["cache"].toObject();
        Cache["artwork256"] = findChild<QCheckBox*>("hc.settings.tags.artwork256")->isChecked();
        for (const auto* Key : {"missingDays", "offlineVolumeDays", "maxBytes"})
            Cache[Key] = findChild<QComboBox*>("hc.settings.tags." + QString::fromLatin1(Key))->currentData().toLongLong();
        Tags["cache"] = Cache;
        Tags=findChild<hc::tag::TagSettingsPage*>()->Store(Tags);
        General["tags"] = Tags;
    }
    General["comic"] = findChild<hc::comic::ComicSettingsPage*>()->Store(hc::comic::ComicSettings::From(General["comic"].toObject())).To();
    hc::settings::AppSettings().Put(hc::settings::Section::General, General);
    // 열린 프로세스·서비스 보기에 새 설정을 바로 반영한다.
    hc::sys::AdminSession().SetIdleTimeout(hc::sys::Settings::Load().helperIdleMinutes * 60000);
    QList<QPointer<QWidget>> Windows;
    if (auto* App = CAppWindows::Existing())
        for (auto* Main : App->All()) Windows.append(Main);
    if (Windows.isEmpty() && parentWidget()) Windows.append(parentWidget()->window());
    for (const auto& Main : Windows) if (Main)
        for (auto* View : Main->findChildren<CSystemView*>()) View->ApplySettings();
    auto Appearance = hc::settings::AppSettings().Read(hc::settings::Section::Appearance).toObject();
    storeDisplayAppearance(Appearance);
    Appearance["watercolorTheme"] = themeSettings_->Save();
    Appearance["watercolorPresets"] = themeSettings_->SaveLibrary();
    if (!hc::settings::AppSettings().Put(hc::settings::Section::Appearance, Appearance)) return false;
    SaveSettings_PluginList();
    if (!hc::settings::AppSettings().Commit()) {
        hc::ui::MessageDialog Message(QMessageBox::Warning, tr("설정 저장 실패"),
            tr("편집 내용은 창에 유지됩니다. 다시 읽으면 디스크의 설정으로 돌아갑니다.\n%1").arg(hc::settings::AppSettings().Error()), QMessageBox::Close, this);
        auto* Reload = Message.addButton(tr("디스크에서 다시 읽기"), QMessageBox::ResetRole);
        Message.exec();
        if (Message.clickedButton() == Reload) { hc::settings::AppSettings().Reload(); committedSettings_ = hc::settings::AppSettings().Object(); hc::settings::AppSettings().BeginEdit(); SetListView(listView_); LoadSettings(); }
        return false;
    }
    // 미리 듣기 세션은 대상 확장자·꺼내기 상한을 캐시하므로 저장 직후 다시 읽힌다.
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Audio()) {
        Bridge->Audio()->ReloadSettings();
        Bridge->ReloadVideoSettings();
    }
    for (const auto& Main : Windows) if (Main)
        if (auto* Solo = Main->findChild<CSoloMode*>("hc.soloMode")) Solo->ReloadSettings();
    if (passwordSettings_ && !passwordSettings_->Apply()) {
        if (!hc::settings::AppSettings().Replace(PreviousSettings) || !hc::settings::AppSettings().Commit())
            hc::ui::MessageDialog::warning(this, tr("설정 복구 실패"), tr("비밀번호 저장 실패 후 기존 설정을 복구하지 못했습니다. 디스크에서 다시 읽어 주세요."));
        return false;
    }
    if (ColumnsRequested) {
        QSet<CGridView*> Skip; for (const auto& View : Targets) if (View) Skip.insert(View);
        bool Applied = true;
        if (Apply.sync_) for (const auto& Main : Windows)
            if (Main && !hc::columns::SyncOpenViews(Main, ChangedProfiles, Skip, PreviousViews)) { Applied = false; break; }
        if (Applied) for (const auto& View : Targets) if (!View || !View->ApplyColumnProfile(columnEditor_->Profile())) { Applied = false; break; }
        if (!Applied) {
            hc::columns::RestoreViews(PreviousViews);
            const bool Restored = hc::settings::AppSettings().Replace(PreviousSettings) && hc::settings::AppSettings().Commit();
            hc::ui::MessageDialog::warning(this, tr("컬럼 적용 실패"), Restored ? tr("기존 설정을 복구했습니다. 편집 내용을 확인한 후 다시 적용하세요.") : tr("패널 적용 및 설정 복구에 실패했습니다. 디스크 설정을 다시 읽어 주세요.")); return false;
        }
        for (const auto& View : Targets) if (View) { View->SetAutomaticColumns(columnEditor_->AutomaticTab()); emit View->sigViewSettingsChanged(); }

    }
    if (menuSettings_ && !menuSettings_->CommitPrepared()) {
        hc::columns::RestoreViews(PreviousViews);
        const bool Restored = hc::settings::AppSettings().Replace(PreviousSettings) && hc::settings::AppSettings().Commit();
        hc::ui::MessageDialog::warning(this, tr("메뉴 저장 실패"), Restored ? tr("기존 설정과 메뉴를 유지했습니다. 메뉴 페이지에서 오류를 확인하세요.") : tr("메뉴 저장 및 설정 복구에 실패했습니다. 디스크 설정을 확인하세요.")); return false;
    }
    if (!findChild<hc::tag::TagSettingsPage*>()->ApplyApproval()) {
        hc::columns::RestoreViews(PreviousViews);
        const bool Restored=hc::settings::AppSettings().Replace(PreviousSettings) && hc::settings::AppSettings().Commit();
        hc::ui::MessageDialog::warning(this,QCoreApplication::translate("TagCommands",hc::tag::EngineApprovalFailure),Restored ?
            tr("파일과 종속 DLL을 다시 검토하세요. 이전 설정을 복원했습니다.") : tr("승인 실패 후 기존 설정을 복구하지 못했습니다."));
        return false;
    }
    books_->Applied();
    hc::columns::ValueCache::Shared().Configure(Options);
    TyStPlugInMgr::GetInstance()->Refresh();
    TyStCommandMgr::GetInstance()->Refresh();
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) {
        Bridge->ApplyPackageVerification();
        for (const auto& Main : Windows) if (Main)
            Bridge->RunFrom(Main, [Bridge](CommandWindow*) {
                Bridge->ReloadMenu(); Bridge->RefreshShortcutLabels(); Bridge->RefreshFunctionBar();
            });
    }
    CmpPanel::ApplyPluginConsent();
    if (FlatChanged) for (const auto& Main : Windows) if (Main)
        for (auto* Panel : CPanelSet::All(Main)) Panel->RefreshFlatProfiles();
    if (ColumnsRequested || FlatChanged) columnEditor_->MarkSaved();
    if (resetListModeDraft_ && listView_) { listView_->SetListMode("inherit"); resetListModeDraft_ = false; }
    if (thumbnailSettings_->ClearRequested()) {
        for (const auto& Main : Windows) if (Main)
            for (auto* View : Main->findChildren<CGridView*>()) View->ClearThumbnailCache();
        thumbnailSettings_->MarkApplied();
    }
    auto* ClearTags = findChild<QPushButton*>("hc.settings.tags.clear");
    if (ClearTags->isChecked() && Tags["version"].toInt()==1) {
        ClearTags->setChecked(false);
        const auto Config = hc::settings::Paths().directory_;
        auto* Watcher = new QFutureWatcher<bool>(qApp);
        auto* Verify = findChild<QPushButton*>("hc.settings.tags.verify");
        Verify->setEnabled(false);
        ClearTags->setEnabled(false);
        findChild<QLabel*>("hc.settings.tags.result")->setText(tr("캐시를 비우는 중…"));
        connect(Watcher, &QFutureWatcherBase::finished, qApp, [Watcher, Dialog=QPointer<QMainOpts>(this)] {
            Watcher->deleteLater();
            if (Dialog) {
                Dialog->findChild<QPushButton*>("hc.settings.tags.verify")->setEnabled(true);
                Dialog->findChild<QPushButton*>("hc.settings.tags.clear")->setEnabled(true);
                Dialog->findChild<QLabel*>("hc.settings.tags.result")->setText(
                    Watcher->result() ? tr("캐시를 비웠습니다.") : tr("캐시 비우기 실패"));
                Dialog->refreshTagCacheUsage();
            }
            if (Watcher->result()) {
                hc::columns::ValueCache::Shared().Clear();
                hc::columns::PluginFields::Instance().Refresh();
            } else {
                const auto Error = hc::ui::DescribeError("tag-cache-clear");
                hc::ui::MessageDialog::warning(QApplication::activeWindow(), tr("태그 캐시 비우기 실패"),
                    Error.Summary());
            }
        });
        Watcher->setFuture(QtConcurrent::run([Config, Tags] {
            const auto Database=QDir(Config).filePath("meta/meta.db");
            if (!QFileInfo::exists(Database)) return true;
            if (!hc::meta::TagsEnabled(Tags)) return hc::meta::SqliteMetaStore(Database,{}).Clear().HasValue();
            const auto Service = hc::meta::Service::Shared(Config, Tags);
            return Service && Service->ClearCache().HasValue();
        }));
    }
    hc::columns::PluginFields::Instance().RefreshIfChanged();
    auto* Colors = TyStColorSchemeMgr::GetInstance();
    Colors->Refresh();
    const auto Scheme = Colors->Current();
    emit Colors->sigColorSchemeChanged(Scheme);
    emit NotifyColorSchemeChanged(Scheme);
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->FileJobs()->ApplyDefaults();
    for (const auto& Owner : Windows) if (Owner) for (auto* Model : Owner->findChildren<CFSModel*>()) {
        if (PreviousSettings["connections"] != connections_->Draft() && hc::remote::panel::IsRemote(Model->WorkspaceLocation())) {
            hc::workspace::TabState Tab; Tab.location_ = Model->WorkspaceLocation();
            if (!hc::remote::panel::IsPeer(Tab.location_)
                && (Model->HasPlaceholder() || hc::remote::panel::Profile(connections_->Draft(), hc::remote::panel::Id(Tab.location_)).isEmpty()))
                RestoreWorkspaceLocation(Model, Tab);
        }
        Model->ApplyDirectorySizeSettings(); Model->ApplyRefreshSettings();
        Model->SetEverythingDisplayInterval(hc::quickfind::Settings::FromJson(
            hc::settings::AppSettings().CommittedObject()["general"].toObject()["quickFind"].toObject()).everythingDisplayIntervalMs_);
    }
    committedSettings_ = hc::settings::AppSettings().Object();
    if (auto* Startup = findChild<QComboBox*>("hc.settings.fileIndex.startup")) {
        const auto Mode = static_cast<hc::index::StartupMode>(Startup->currentData().toInt());
        // Set when the user confirmed the SYSTEM privilege warning for a writable installation.
        const bool AcceptRisk = Startup->property("hc.acceptWritableInstallRisk").toBool();
        if (Mode != hc::index::UserStartupMode() && !hc::index::SelectUserStartupMode(Mode, [AcceptRisk](bool Enable) {
                return hc::index::ApplyIndexAdmin("index.serviceMode", {{"enable", Enable}, {"acceptWritableInstallRisk", Enable && AcceptRisk}});
            })) {
            hc::ui::MessageDialog::warning(this, tr("파일 색인"), tr("색인기 실행 방식을 적용할 수 없습니다. 서비스 모드에는 관리자 권한과, 정션·심볼릭 링크가 없는 설치 폴더가 필요합니다."));
            return false;
        }
        Startup->setProperty("hc.acceptWritableInstallRisk", false);
    }
    if (auto* Theme = findChild<QComboBox*>("hc.settings.theme")) {
        const QSignalBlocker Block(Theme);
        const auto Mode = committedSettings_["general"].toObject()["themeMode"].toString(hc::defaults::DefaultValue("general/themeMode").toString());
        const int Index = Mode == "system" ? 2 : Scheme.IsDarkMode ? 1 : 0;
        Theme->setCurrentIndex(Index);
        if (auto* Card = findChild<fm::ui::ThemeModeCard*>("hc.settings.themeCard" + QString::number(Index))) Card->setChecked(true);
    }
    connections_->Committed();
    if (auto* Page = findChild<hc::remote::peer::ui::Accept*>()) Page->Commit();
    themeModeEdited_ = false;
    // 다른 설정은 이 시점에 이미 확정됐다. 별칭 변경 실패로 되돌리지 않는다.
    if (auto* Failure = aliases_->Apply()) {
        findChild<QLabel*>("hc.settings.saveStatus")->setText(tr("설정 저장 완료 · OS 통합 변경 실패"));
        search_->Reveal(Failure);
        return false;
    }
    // 신뢰 목록의 기록 실패는 다시 적용해야 할 변경으로 통지된다. 성공 표시와 창 닫기를 보류한다.
    bool PendingTrust = false;
    const auto CommitWatch = connect(gitSettings_, &hc::git::ui::SettingsPage::edited, this, [&] { PendingTrust = true; });
    gitSettings_->Commit();
    disconnect(CommitWatch);
    if (PendingTrust) {
        findChild<QLabel*>("hc.settings.saveStatus")->setText(tr("Git 신뢰 목록을 저장하지 못했습니다. 다시 적용하십시오."));
        search_->SelectPage(gitSettings_);
        return false;
    }
    // 목록과 배치는 저장이 끝난 뒤에 바꾼다. 저장하지 못했으면 초안에 남는다.
    workspaceSettings_->Apply();
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Workspaces()) Bridge->Workspaces()->ApplySettings();
    GitPanel::Initialize();
    for (auto* Top : QApplication::topLevelWidgets()) for (auto* Panel : CPanelSet::All(Top))
        if (Panel->Git()) Panel->Git()->ReloadSettings();
    if (auto* Status = findChild<QLabel*>("hc.settings.saveStatus")) Status->setText(tr("적용 완료 · 이후 변경은 다시 적용하거나 취소하세요."));
    return true;
}

void QMainOpts::storeDisplayAppearance(QJsonObject& Appearance) const
{
    Appearance["inverseCursor"] = inverseCursor_->isChecked();
    Appearance["inverseSelection"] = inverseSelection_->isChecked();
    Appearance["fonts"] = fontSettings_->Fonts(Appearance["fonts"].toObject());
}

void QMainOpts::SaveSettings_PluginList()
{
    pluginManagement_->Save(hc::settings::AppSettings());
    TyStPlugInMgr::GetInstance()->Refresh();
}

void QMainOpts::loadDisplayAppearance(const TyColorScheme& Scheme)
{
    inverseCursor_->setChecked(Scheme.IsInverseCursor);
    inverseSelection_->setChecked(Scheme.IsInverseSelect);
}

void QMainOpts::RefreshPluginList()
{
    pluginManagement_->Load(hc::settings::AppSettings());
    const auto StPlugInMgr = TyStPlugInMgr::GetInstance();
    StPlugInMgr->Refresh();

    ui.tblWLX->clearContents();
    ui.tblWLX->setRowCount( 0 );

    for( uint32_t Idx = 0; Idx < StPlugInMgr->GetWLXCount(); ++Idx )
    {
        const auto Row = ui.tblWLX->rowCount();
        ui.tblWLX->setRowCount( Row + 1 );
        ui.tblWLX->setItem( Row, 0, new QTableWidgetItem( QDir::toNativeSeparators(StPlugInMgr->GetWLXFilePath( Idx )) ) );
        ui.tblWLX->setItem( Row, 1, new QTableWidgetItem( StPlugInMgr->GetWLXDetect( Idx ) ) );
    }
}

///////////////////////////////////////////////////////////////////////////////
/// TitleBar

void QMainOpts::on_btnClose_clicked( bool checked /* = false */ )
{
    on_btnCancel_clicked( checked );
}

///////////////////////////////////////////////////////////////////////////////
/// Left

void QMainOpts::on_lstOptCate_currentItemChanged( QListWidgetItem* Current, QListWidgetItem* Previous )
{
    Q_UNUSED(Previous);
    if (!Current || !search_ || !Current->data(Qt::UserRole).isValid()) return;
    search_->SelectPage(ui.stkOpts->widget(Current->data(Qt::UserRole).toInt()));
}

///////////////////////////////////////////////////////////////////////////////
/// Content

void QMainOpts::on_btnAddWLX_clicked( bool checked )
{
    const auto FileFullPath = QFileDialog::getOpenFileName( this, tr( "WLX 플러그인 열기" ), QApplication::applicationDirPath(),
                                                        tr( "WLX (*.wlx *.wlx64)" ) );

    if( FileFullPath.isEmpty() == true )
        return;

    TyPlugInWLX WLX;
    // Registration records a path only. The manifest review inspects the DLL
    // asynchronously, and SDK exports are called only by the approved host.
    WLX.FileFullPath = FileFullPath;
    WLX.IsContain64Bit = FileFullPath.endsWith("64", Qt::CaseInsensitive);
    WLX.hostEnabled_ = true;

    TyStPlugInMgr::GetInstance()->SetWLXOpts( UINT_MAX, WLX );
    RefreshPluginList();
}

void QMainOpts::on_btnRemoveWLX_clicked( bool checked )
{
    QSet< int > SelectedRows;
    for( auto& Item : ui.tblWLX->selectedItems() )
        SelectedRows.insert( Item->row() );

    const auto StPlugInMgr = TyStPlugInMgr::GetInstance();

    auto Rows = SelectedRows.values(); std::sort(Rows.begin(), Rows.end(), std::greater<int>{});
    for( auto Row : Rows )
    {
        ui.tblWLX->removeRow( Row );
        StPlugInMgr->DelWLXOpts( Row );
    }
    RefreshPluginList();
}

///////////////////////////////////////////////////////////////////////////////
/// Footer

void QMainOpts::on_btnOK_clicked( bool checked )
{
    if (!gitSettings_->DeferSave(true) && SaveSettings()) accept();
}

void QMainOpts::on_btnCancel_clicked( bool checked )
{
    reject();
}

void QMainOpts::on_btnApply_clicked( bool checked )
{
    SaveSettings();
}

void QMainOpts::refreshTagCacheUsage()
{
    const auto Database = QDir(hc::settings::Paths().directory_).filePath("meta/meta.db");
    const auto Generation = ++tagUsageGeneration_;
    auto* Watcher = new QFutureWatcher<std::optional<hc::meta::CacheUsage>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation] {
        Watcher->deleteLater();
        if (Generation != tagUsageGeneration_) return;
        const auto Usage = Watcher->result();
        auto* Bar = findChild<QProgressBar*>("hc.settings.tags.meter");
        auto* Label = findChild<QLabel*>("hc.settings.tags.usage");
        if (!Usage) {
            Bar->setValue(0);
            Label->setText(tr("크기를 확인할 수 없습니다."));
            return;
        }
        const auto Limit = findChild<QComboBox*>("hc.settings.tags.maxBytes")->currentData().toLongLong();
        Bar->setValue(Limit > 0 ? int(qMin(1000.0,1000.0 * Usage->bytes_ / Limit)) : 0);
        const auto MB = Usage->bytes_ / 1048576.0;
        Label->setText(tr("%1 MB · %2개 파일").arg(QLocale().toString(MB,'f',MB > 0 && MB < 1 ? 2 : 0),
            QLocale().toString(Usage->files_)));
    });
    Watcher->setFuture(QtConcurrent::run([Database] {
        return hc::meta::SqliteMetaStore(Database,{}).Usage();
    }));
}

void QMainOpts::verifyTagCache()
{
    // Verification is immediate. Never prune with a draft that Cancel can discard.
    const auto Tags = hc::settings::AppSettings().CommittedObject()["general"].toObject()["tags"].toObject();
    if (Tags["version"].toInt() != 1) return;
    const auto Options = hc::meta::StoreOptions::FromCache(Tags["cache"].toObject());
    const auto Database = QDir(hc::settings::Paths().directory_).filePath("meta/meta.db");
    auto* Verify = findChild<QPushButton*>("hc.settings.tags.verify");
    auto* Clear = findChild<QPushButton*>("hc.settings.tags.clear");
    auto* Status = findChild<QLabel*>("hc.settings.tags.result");
    Verify->setEnabled(false);
    Clear->setEnabled(false);
    Status->setText(tr("캐시 검증 중…"));
    auto* Watcher = new QFutureWatcher<std::optional<hc::meta::CleanupCount>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Verify, Clear, Status] {
        Watcher->deleteLater();
        const auto Count = Watcher->result();
        Verify->setEnabled(true);
        Clear->setEnabled(true);
        Status->setText(Count ? tr("검증 완료 · 파일 %1행 · 축소본 %2행 삭제")
            .arg(QLocale().toString(Count->files_),QLocale().toString(Count->artwork_))
            : hc::ui::DescribeError("tag-cache-verify").Summary());
        refreshTagCacheUsage();
    });
    Watcher->setFuture(QtConcurrent::run([Database, Options]() -> std::optional<hc::meta::CleanupCount> {
        hc::meta::CleanupCount Count;
        if (!QFileInfo::exists(Database)) return Count;
        hc::meta::SqliteMetaStore Store(Database,{},Options);
        if (!Store.Maintain(QDateTime::currentSecsSinceEpoch(),true,&Count).HasValue()) return {};
        return Count;
    }));
}

void QMainOpts::initialize()
{
    ui.lstOptCate->clear();

    // A hidden column editor still contributes its full minimum height to the
    // stacked layout. The viewport keeps that height local to this page.
    auto* ColumnsScroll = new QScrollArea(ui.pgCustomColumns); ColumnsScroll->setObjectName("hc.settings.columnsScroll");
    ColumnsScroll->setWidgetResizable(true); ColumnsScroll->setFrameShape(QFrame::NoFrame);
    columnEditor_ = new QtColumnProfileEditor; ColumnsScroll->setWidget(columnEditor_);
    connect(columnEditor_, &QtColumnProfileEditor::ProfileSelected, this, [this] {
        int Count = 0; const auto Apply = columnEditor_->Targets(); auto* Opposite = OppositeList(listView_);
        if (listView_ && parentWidget()) {
            for (auto* View : parentWidget()->window()->findChildren<CGridView*>())
                if (View->ColumnProfile().id_ == columnEditor_->Profile().id_
                    && !(Apply.current_ && View == listView_) && !(Apply.opposite_ && View == Opposite)) ++Count;
        }
        columnEditor_->SetSyncCount(Count);
    });
    ui.pgCustomColumns->layout()->addWidget(ColumnsScroll);

    auto* NavigationPage = new QWidget(ui.stkOpts); NavigationPage->setObjectName("hc.settings.navigation");
    ui.stkOpts->addWidget(NavigationPage); ui.lstOptCate->addItem(tr("탐색"));
    auto* NavigationLayout = new QVBoxLayout(NavigationPage);
    auto* NavigationHeader = new fm::ui::DialogHeader(NavigationPage);
    NavigationHeader->setTitle(tr("탐색")); NavigationHeader->setSubtitle(tr("폴더 이동, 빠른 찾기와 자동 새로고침 동작을 설정합니다."));
    NavigationLayout->addWidget(NavigationHeader);
    auto* NavigationTabs = new QTabWidget(NavigationPage); NavigationTabs->setObjectName("hc.navigation.tabs");
    NavigationTabs->setAccessibleName(tr("탐색 설정 범주")); NavigationLayout->addWidget(NavigationTabs, 1);
    auto* NavigationGeneral = new QWidget(NavigationTabs); auto* NavigationGeneralLayout = new QVBoxLayout(NavigationGeneral);
    NavigationTabs->addTab(NavigationGeneral, tr("폴더 이동"));
    focusPreviousDirectory_ = new QCheckBox(tr("상위 폴더(..)로 이동할 때 방금 나온 폴더에 커서 놓기"), NavigationGeneral);
    focusPreviousDirectory_->setObjectName("hc.navigation.focusPreviousDirectory");
    NavigationGeneralLayout->addWidget(focusPreviousDirectory_);
    auto* NavigationNote = new QLabel(tr("좌우 패널에 모두 적용합니다. 끄면 상위 폴더 목록의 첫 항목에 커서를 놓습니다."), NavigationPage);
    NavigationNote->setWordWrap(true); NavigationGeneralLayout->addWidget(NavigationNote); NavigationGeneralLayout->addStretch();
    auto* QuickPage = new QWidget(NavigationTabs); NavigationTabs->addTab(QuickPage, tr("빠른 찾기"));
    auto* QuickLayout = new QVBoxLayout(QuickPage);
    auto* QuickEnabled = new QCheckBox(tr("빠른 찾기 기능 사용(&Q)"), QuickPage);
    QuickEnabled->setObjectName("hc.navigation.quickFind.enabled"); QuickLayout->addWidget(QuickEnabled);
    auto* QuickOptions = new QGroupBox(tr("빠른 찾기 동작"), QuickPage); QuickLayout->addWidget(QuickOptions);
    auto* QuickForm = new QFormLayout(QuickOptions);
    const auto QuickChoice = [QuickOptions, QuickForm](const char* Key, const QString& Caption, const QList<QPair<QString, QString>>& Items) {
        auto* Choice = new QComboBox(QuickOptions); Choice->setObjectName("hc.navigation.quickFind." + QString::fromLatin1(Key));
        for (const auto& Item : Items) Choice->addItem(Item.first, Item.second);
        QuickForm->addRow(Caption, Choice);
    };
    QuickChoice("activation", tr("활성화 방법(&A):"), {{tr("Ctrl+Alt+글자"), "ctrl-alt"}, {tr("글자 입력"), "typing"}});
    QuickChoice("scope", tr("검색 범위(&S):"), {{tr("현재 패널의 파일 목록"), "panel"}, {tr("색인 검색"), "everything"}});
    QuickChoice("match", tr("검색 방법(&M):"), {{tr("검색어로 시작"), "starts"}, {tr("검색어 포함"), "contains"}, {tr("검색어로 끝남"), "ends"}});
    QuickChoice("result", tr("결과 표시(&R):"), {{tr("필터링"), "filter"}, {tr("커서 이동 (기본값)"), "cursor"}});
    auto* QuickHighlight = new QCheckBox(tr("일치하는 부분 문자열 강조 표시(&H)"), QuickOptions);
    QuickHighlight->setObjectName("hc.navigation.quickFind.highlight"); QuickForm->addRow(QuickHighlight);
    auto* QuickKorean = new QCheckBox(tr("한글 초성 검색 사용 (현재 패널 및 색인 검색)"), QuickPage);
    QuickKorean->setObjectName("hc.navigation.quickFind.everythingKorean"); QuickLayout->addWidget(QuickKorean);
    auto* EverythingOptions = new QGroupBox(tr("색인 결과 표시"), QuickPage); QuickLayout->addWidget(EverythingOptions);
    auto* EverythingForm = new QFormLayout(EverythingOptions);
    auto* EverythingInterval = new QSpinBox(EverythingOptions);
    EverythingInterval->setObjectName("hc.navigation.quickFind.everythingDisplayIntervalMs");
    EverythingInterval->setRange(hc::quickfind::Settings::MinimumDisplayInterval, hc::quickfind::Settings::MaximumDisplayInterval);
    EverythingInterval->setSingleStep(50); EverythingInterval->setSuffix(tr(" ms")); EverythingInterval->setValue(500);
    EverythingInterval->setToolTip(tr("응답을 받은 뒤 파일 패널에 결과를 추가하는 간격입니다. 첫 결과와 마지막 결과는 준비되는 대로 표시합니다. 검색 요청 간격이나 색인 응답 대기 시간에는 영향을 주지 않습니다."));
    EverythingForm->addRow(tr("색인 응답 표시 주기(&E):"), EverythingInterval);
    auto* QuickNote = new QLabel(tr("파일 목록에서 입력을 시작하면 상단 검색창으로 이동하여 첫 글자부터 이어서 입력합니다.\n커서 이동은 전체 목록을 유지하며 첫 일치 항목으로 이동합니다. 위·아래 화살표로 이전·다음 일치 항목을 찾습니다.\n검색창에서 Ctrl+S를 누르면 검색어를 유지한 채 필터링과 커서 이동을 전환합니다.\n색인 검색은 결과를 순차적으로 가져와 파일 패널에 누적 표시합니다. Ctrl+S로 기준 검색 결과 안에서 커서 이동·필터링을 전환하며, Ctrl+Alt+F로 전체 검색에 돌아갑니다. Ctrl+F는 설정 범위, Ctrl+Alt+F는 설정한 색인 엔진에서 검색합니다.\n현재 패널과 색인 검색에서 한글 초성으로 파일명을 찾습니다(예: ㅂㄱㅅ → 보고서). 이름 변경 중에는 빠른 찾기를 활성화하지 않습니다.\n자동 모드는 준비된 HC 색인기로 검색하고, 준비 중이면 Everything을 사용합니다. Esc를 누르면 빠른 찾기를 닫고 목록으로 돌아갑니다.\n‘검색어로 끝남’의 확장자 처리 방식은 파일 색인의 검색 탭에서 설정합니다."), QuickPage);
    QuickNote->setWordWrap(true); QuickLayout->addWidget(QuickNote); QuickLayout->addStretch();
    connect(QuickEnabled, &QCheckBox::toggled, QuickOptions, &QWidget::setEnabled);
    auto* RefreshScroll = new QScrollArea(NavigationTabs); RefreshScroll->setWidgetResizable(true); RefreshScroll->setFrameShape(QFrame::NoFrame);
    NavigationTabs->addTab(RefreshScroll, tr("새로고침"));
    auto* RefreshBody = new QWidget; RefreshScroll->setWidget(RefreshBody); auto* RefreshLayout = new QVBoxLayout(RefreshBody);
    auto* Notifications = new QGroupBox(tr("파일시스템 변경 통지로 자동 새로고침"), RefreshBody);
    auto* NotificationLayout = new QVBoxLayout(Notifications); RefreshLayout->addWidget(Notifications);
    const auto RefreshCheck = [](QVBoxLayout* Layout, const char* Key, const QString& Caption) {
        auto* Check = new QCheckBox(Caption, Layout->parentWidget()); Check->setObjectName("hc.navigation.refresh." + QString::fromLatin1(Key));
        Layout->addWidget(Check); return Check;
    };
    RefreshCheck(NotificationLayout, "names", tr("파일 생성·삭제·이름 변경 시 새로고침(&C)"));
    RefreshCheck(NotificationLayout, "metadata", tr("파일 크기·날짜·속성 변경 시 새로고침(&S)"));
    RefreshCheck(NotificationLayout, "appendNewEntries", tr("추가된 파일을 목록 맨 뒤에 표시(&P)"));
    auto* OrderNote = new QLabel(tr("기본값은 현재 정렬 순서 적용입니다. 맨 뒤에 표시한 항목은 수동 새로고침이나 정렬 변경 시 다시 정렬합니다."), Notifications);
    OrderNote->setWordWrap(true); NotificationLayout->addWidget(OrderNote);
    RefreshCheck(NotificationLayout, "pauseInBackground", tr("백그라운드일 때 새로고침 보류(&R)"));
    RefreshCheck(NotificationLayout, "updateFooter", tr("하단 정보 새로고침 · 파일 개수와 크기(&F)"));
    RefreshCheck(NotificationLayout, "updateHeader", tr("상단 정보 새로고침 · 디스크 여유 공간(&H)"));
    auto* Exclusions = new QFormLayout; NotificationLayout->addLayout(Exclusions);
    auto* Excluded = new QLineEdit(Notifications); Excluded->setObjectName("hc.navigation.refresh.excludedDrives");
    Excluded->setPlaceholderText(tr("예: C:;D:;\\\\server\\share")); Excluded->setAccessibleName(tr("자동 새로고침 제외 드라이브"));
    Exclusions->addRow(tr("자동 새로고침 제외(&I):"), Excluded);
    auto* ExcludedNote = new QLabel(tr("세미콜론으로 구분합니다. 제외 위치에는 통지와 주기 새로고침을 모두 적용하지 않습니다. 수동 새로고침은 사용할 수 있습니다."), Notifications);
    ExcludedNote->setWordWrap(true); NotificationLayout->addWidget(ExcludedNote);
    auto* Fallback = new QGroupBox(tr("파일시스템 변경 통지를 사용할 수 없는 위치"), RefreshBody);
    auto* FallbackLayout = new QVBoxLayout(Fallback); RefreshLayout->addWidget(Fallback);
    auto* Poll = RefreshCheck(FallbackLayout, "fallbackEnabled", tr("변경 통지 미지원 시 일정 주기로 자동 새로고침(&A)"));
    auto* IntervalForm = new QFormLayout; FallbackLayout->addLayout(IntervalForm);
    auto* Interval = new QSpinBox(Fallback); Interval->setObjectName("hc.navigation.refresh.fallbackSeconds");
    Interval->setRange(1, 86400); Interval->setSuffix(tr(" 초")); IntervalForm->addRow(tr("새로고침 주기(&T):"), Interval);
    connect(Poll, &QCheckBox::toggled, Interval, &QWidget::setEnabled); Interval->setEnabled(false);
    auto* FallbackNote = new QLabel(tr("기본값: 꺼짐 · 주기 15초. 네트워크·플러그인 등 변경 통지를 사용할 수 없는 활성 탭에 적용합니다. 통지를 사용할 수 있는 위치는 주기적으로 다시 읽지 않습니다."), Fallback);
    FallbackNote->setWordWrap(true); FallbackLayout->addWidget(FallbackNote); RefreshLayout->addStretch();
    ui.lstOptCate->setResizeMode( QListView::Adjust );
    ui.lstOptCate->setSpacing(0);
    ui.lstOptCate->setUniformItemSizes(false);
    ui.lstOptCate->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    // TyEnSizeStyle 과 순서가 일치해야 한다.
    const auto SizeInStyles = QStringList() << "Bytes" << "KBytes"
        << tr("유동적( x.xxx k/M/G )")
        << tr("유동적( x.xx  k/M/G )")
        << tr("유동적( x.x   k/M/G )")
        << tr("유동적( x     k/M/G )")
        << tr("유동적( x.xxx k/M/G/T )")
        << tr("유동적( x.xx  k/M/G/T )")
        << tr("유동적( x.x   k/M/G/T )")
        << tr("유동적( x     k/M/G/T )")
        << tr("유동적( x.x   k/M )")
        << tr("유동적( x     k/M )")
        ;

    ui.cbxHeaderSizeDisplay->clear();
    ui.cbxHeaderSizeDisplay->addItems( SizeInStyles );
    ui.cbxHeaderSizeDisplay->setEditable( true );
    ui.cbxHeaderSizeDisplay->lineEdit()->setReadOnly( true );
    ui.cbxHeaderSizeDisplay->lineEdit()->setAlignment( Qt::AlignCenter );
    ui.cbxFooterSizeDisplay->clear();
    ui.cbxFooterSizeDisplay->addItems( SizeInStyles );
    ui.cbxFooterSizeDisplay->setEditable( true );
    ui.cbxFooterSizeDisplay->lineEdit()->setReadOnly( true );
    ui.cbxFooterSizeDisplay->lineEdit()->setAlignment( Qt::AlignCenter );


}

void QMainOpts::initializeDesignPages(hc::ui::AliasBackend* Backend)
{
    const auto Page = [this](const QString& Title, const QString& Description) {
        auto* Widget = new QWidget(ui.stkOpts); auto* Layout = new QVBoxLayout(Widget);
        auto* Header = new fm::ui::DialogHeader(Widget); Header->setTitle(Title); Header->setSubtitle(Description); Layout->addWidget(Header);
        ui.stkOpts->addWidget(Widget); return Widget;
    };
    const auto DisabledCombo = [](QFormLayout* Form, const QString& Title, const QStringList& Choices, const QString& Reason) {
        auto* Combo = new QComboBox; Combo->addItems(Choices); Combo->setEnabled(false); Combo->setToolTip(Reason); Combo->setAccessibleDescription(Reason); Form->addRow(Title, Combo);
    };
    themeSettings_ = new hc::ui::ThemeSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(themeSettings_);
    auto* General = Page(tr("일반 · 모양"), tr("테마·강조색과 시작 동작을 설정합니다. 적용 전 변경은 초안에 유지됩니다."));
    auto* GeneralLayout = qobject_cast<QVBoxLayout*>(General->layout());
    auto* GeneralScroll = new QScrollArea(General); GeneralScroll->setWidgetResizable(true); GeneralScroll->setFrameShape(QFrame::NoFrame); GeneralScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); GeneralLayout->addWidget(GeneralScroll, 1);
    auto* GeneralBody = new QWidget; GeneralScroll->setWidget(GeneralBody); auto* GeneralGrid = new QGridLayout(GeneralBody); GeneralGrid->setColumnStretch(0, 1); GeneralGrid->setColumnStretch(1, 1);
    GeneralGrid->setContentsMargins(0, 0, 0, 0); GeneralGrid->setSpacing(12);
    auto* ThemeCard = new QGroupBox(tr("테마"), GeneralBody); auto* ThemeForm = new QVBoxLayout(ThemeCard); GeneralGrid->addWidget(ThemeCard, 0, 0);
    ThemeForm->setContentsMargins(14, 12, 14, 14); ThemeForm->setSpacing(8);
    auto* Modes = new QHBoxLayout; ThemeForm->addLayout(Modes);
    auto* Theme = new QComboBox(General); Theme->setObjectName("hc.settings.theme"); Theme->addItems({tr("라이트"), tr("다크"), tr("시스템")}); Theme->hide();
    auto* Group = new QButtonGroup(this); Group->setExclusive(true);
    for (int I : {2, 0, 1}) {
        auto* Mode = new fm::ui::ThemeModeCard(ThemeCard); Mode->setObjectName("hc.settings.themeCard" + QString::number(I));
        Mode->setMode(I == 2 ? fm::ui::ThemeModeCard::System : I == 1 ? fm::ui::ThemeModeCard::Dark : fm::ui::ThemeModeCard::Light);
        Mode->setText(I == 2 ? tr("시스템(&Y)") : I == 1 ? tr("다크(&K)") : tr("라이트(&L)"));
        Mode->setCheckable(true); Group->addButton(Mode, I); Modes->addWidget(Mode);
    }
    connect(Group, &QButtonGroup::idClicked, this, [this, Theme](int Index) { themeModeEdited_ = true; Theme->setCurrentIndex(Index); });
    connect(Theme, &QComboBox::currentIndexChanged, this, [this, Group](int Value) {
        themeModeEdited_ = true;
        if (auto* B = Group->button(Value)) B->setChecked(true);
    });
    auto* Accent = new fm::ui::AccentPicker(ThemeCard); Accent->setObjectName("hc.settings.accent"); ThemeForm->addWidget(new QLabel(tr("강조색 · 버튼·진행·선택"), ThemeCard)); ThemeForm->addWidget(Accent);
    connect(Accent, &fm::ui::AccentPicker::accentChosen, this, [this](const auto& Color) { themeSettings_->SetAccent(Color); });
    connect(Accent, &fm::ui::AccentPicker::customRequested, this, [this, Accent] { const auto Color = QColorDialog::getColor(Accent->current().value_or(fm::style::ThemeManager::instance().colors()[fm::style::Token::Accent]), this); if (Color.isValid()) { Accent->setCurrent(Color); themeSettings_->SetAccent(Color); } });
    auto* SystemAccent = new QCheckBox(tr("Windows 강조색 사용"), ThemeCard); SystemAccent->setObjectName("hc.settings.systemAccent"); ThemeForm->addWidget(SystemAccent);
    connect(SystemAccent, &QCheckBox::toggled, this, [this](bool On) { themeSettings_->SetSystemAccent(On); });
    themeSettings_->onChanged_ = [this, Accent, SystemAccent, Group] {
        Accent->setCurrent(themeSettings_->Scheme().seeds.accent); const QSignalBlocker Block(SystemAccent); SystemAccent->setChecked(themeSettings_->Scheme().seeds.useSystemAccent);
        for (auto* B : Group->buttons()) static_cast<fm::ui::ThemeModeCard*>(B)->setAccent(themeSettings_->Scheme().seeds.accent.value_or(fm::style::ThemeManager::instance().colors()[fm::style::Token::Accent]));
    };
    auto* DarkTitle = new QCheckBox(tr("다크 테마에서 제목 표시줄도 어둡게"), ThemeCard); DarkTitle->setObjectName("hc.settings.darkTitle"); ThemeForm->addWidget(DarkTitle);
    ThemeForm->addStretch();
    auto* Startup = new QGroupBox(tr("시작과 창"), GeneralBody); auto* StartupForm = new QFormLayout(Startup); StartupForm->setRowWrapPolicy(QFormLayout::WrapLongRows); GeneralGrid->addWidget(Startup, 0, 1);
    StartupForm->setContentsMargins(14, 12, 14, 14); StartupForm->setVerticalSpacing(8);
    auto* StartMode = new QComboBox(Startup); StartMode->setObjectName("hc.settings.startup"); StartMode->addItems({tr("마지막 탭과 폴더 복원"), tr("기본 작업공간으로 시작")}); StartupForm->addRow(tr("시작할 때"), StartMode);
    auto* Toolbar = new QCheckBox(tr("주 도구모음 표시"), Startup); Toolbar->setObjectName("hc.settings.showMainToolbar"); StartupForm->addRow(SwitchRow(Toolbar, Startup));
    auto* Line = new QCheckBox(tr("명령줄 표시"), Startup); Line->setObjectName("hc.settings.showCommandLine"); StartupForm->addRow(SwitchRow(Line, Startup));
    auto* FunctionBar = new QCheckBox(tr("기능 키 막대 표시"), Startup); FunctionBar->setObjectName("hc.settings.showFunctionBar"); StartupForm->addRow(SwitchRow(FunctionBar, Startup));
    auto* Single = new QCheckBox(tr("창 하나만 실행 · 기존 창에 새 탭"), Startup); Single->setObjectName("hc.settings.singleInstance"); Single->setToolTip(tr("다음 실행부터 적용합니다. 같은 사용자·설정 폴더의 기존 창에 경로를 새 탭으로 전달합니다.")); StartupForm->addRow(SwitchRow(Single, Startup));
    auto* CloseToTray = new QCheckBox(tr("창을 닫으면 트레이로 숨기기"), Startup);
    CloseToTray->setObjectName("hc.settings.closeToTray");
    CloseToTray->setToolTip(tr("트레이 아이콘을 더블클릭하면 창이 다시 열립니다. 종료하려면 아이콘을 우클릭하고 ‘완전히 끝내기’를 선택하세요."));
    StartupForm->addRow(SwitchRow(CloseToTray, Startup));
    auto* StartHyperSearch = new QCheckBox(tr("시작할 때 HyperSearch 실행"), Startup);
    StartHyperSearch->setObjectName("hc.settings.startHyperSearch");
    StartHyperSearch->setToolTip(tr("HyperCommander를 시작할 때 검색 창을 열지 않고 HyperSearch를 알림 영역에서 실행합니다."));
    StartupForm->addRow(SwitchRow(StartHyperSearch, Startup));
    auto* UpdateInterval = new QComboBox(Startup); UpdateInterval->setObjectName("hc.settings.updateCheckInterval");
    UpdateInterval->addItem(tr("안함"), 0); UpdateInterval->addItem(tr("매일"), 1);
    UpdateInterval->addItem(tr("1주일"), 7); UpdateInterval->addItem(tr("30일"), 30);
    UpdateInterval->setAccessibleName(tr("업데이트 점검 주기"));
    UpdateInterval->setToolTip(tr("선택한 주기가 지나면 실행 중 새 버전을 확인합니다. ‘안함’이어도 정보창에서 직접 확인할 수 있습니다."));
    StartupForm->addRow(tr("업데이트 점검 주기(&U)"), UpdateInterval);
    auto* Tabs = Startup; auto* TabForm = StartupForm;
    auto* TabNote = new QLabel(tr("보기·열 설정은 탭별로 기억합니다. 전체 기본값과 현재 탭의 예외는 ‘파일 패널’에서 구분합니다."), Tabs); TabNote->setWordWrap(true); TabForm->addRow(TabNote);
    aliases_ = new hc::ui::OsIntegrationSettings(GeneralBody, Backend);
    GeneralGrid->addWidget(aliases_, 1, 0, 1, 2);
    connect(aliases_, &hc::ui::OsIntegrationSettings::Changed, this, [this] { ui.btnApply->setEnabled(true); });
    GeneralGrid->setRowStretch(2, 1);
    auto* DisplayBody = ui.pgDisplay->findChild<QScrollArea*>("hc.settings.filePanelGeneral")->widget();
    auto* DisplayRows = qobject_cast<QVBoxLayout*>(DisplayBody->layout());
    // 시안 hc-50-settings-09: 카드 두 열 — 왼쪽 기본 보기 · 자동 보기 전환, 오른쪽 미리보기 · 긴 이름(열 폭 같게 · 간격 16).
    // 반 폭 카드라 레이블 열은 160 고정(긴 레이블은 두 줄 — '자동: 이 폭보다 좁으면 / 2줄').
    auto* ListColumns = new fm::ui::CardColumns(2, DisplayBody); listCard_ = ListColumns; listCard_->setObjectName("hc.settings.listPresentation");
    const auto Section = [this, ListColumns](const QString& Caption, int Column) {
        auto* Box = new QGroupBox(Caption, listCard_); auto* Form = new QFormLayout(Box); Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        fm::ui::setupFixedCardForm(Form); ListColumns->addCard(Column, Box); return Form;
    };
    auto* ListForm = Section(tr("기본 보기"), 0);
    auto* PreviewCard = new QGroupBox(tr("미리보기 · 적용 전 예제 · 1줄/2줄"), listCard_); ListColumns->addCard(1, PreviewCard); auto* PreviewRows = new QVBoxLayout(PreviewCard);
    PreviewRows->setContentsMargins(12, 10, 12, 12);
    auto* One = new fm::filelist::RecordPreview(PreviewCard); auto* Two = new fm::filelist::RecordPreview(PreviewCard); One->setObjectName("hc.settings.oneLinePreview"); Two->setObjectName("hc.settings.twoLinePreview");
    const QList<fm::filelist::RecordPreview::Row> PreviewFiles{{"Projects", tr("폴더")}, {tr("긴 파일 이름과 확장자를 보존하는 자료.tar.gz"), "7.2 MB", true}, {"MainWindow.cpp", "24.1 KB", false, true}};
    One->SetRows(PreviewFiles); Two->SetRows(PreviewFiles); PreviewRows->addWidget(One); PreviewRows->addWidget(Two); PreviewRows->addStretch();
    auto* Header = new fm::ui::DialogHeader(ui.pgDisplay); Header->setTitle(tr("파일 패널")); Header->setSubtitle(tr("목록 표시, 크기와 정렬, 아이콘, 탭, 단독 모드를 탭으로 나눕니다.")); qobject_cast<QVBoxLayout*>(ui.pgDisplay->layout())->insertWidget(0, Header);
    // Cursor and selection inversion sit on one line above the previews.
    auto* StateCard = new QWidget(PreviewCard); auto* StateRows = new QHBoxLayout(StateCard); StateRows->setContentsMargins(0, 0, 0, 0); PreviewRows->insertWidget(0, StateCard);
    inverseCursor_ = new QCheckBox(StateCard); inverseCursor_->setObjectName("hc.settings.inverseCursor");
    inverseSelection_ = new QCheckBox(StateCard); inverseSelection_->setObjectName("hc.settings.inverseSelection");
    inverseCursor_->setText(tr("커서 색상 반전")); inverseSelection_->setText(tr("선택 색상 반전")); StateRows->addWidget(inverseCursor_); StateRows->addWidget(inverseSelection_); StateRows->addStretch();
    auto* ChoiceForm = ListForm;
    const auto Choice = [this, &ChoiceForm](const QString& Name, const QString& Label, const QStringList& Items) {
        auto* Combo = new QComboBox(listCard_); Combo->setObjectName(Name); Combo->addItems(Items); ChoiceForm->addRow(Label, Combo); return Combo;
    };
    listDefault_ = Choice("hc.settings.listDefault", tr("기본 보기"), {tr("1줄"), tr("2줄"), tr("자동"), tr("썸네일")});
    oneLineSeparator_ = Choice("hc.settings.oneLineSeparator", tr("1줄 레코드 구분"), {tr("없음"), tr("교차 배경"), tr("구분선"), tr("여백"), tr("메타데이터 틴트")});
    twoLineSeparator_ = Choice("hc.settings.twoLineSeparator", tr("2줄 레코드 구분"), {tr("없음"), tr("교차 배경"), tr("구분선"), tr("여백"), tr("메타데이터 틴트")});
    listDensity_ = Choice("hc.settings.listDensity", tr("행 밀도"), {tr("조밀"), tr("보통"), tr("여유")});
    ChoiceForm = Section(tr("긴 이름"), 1); ListForm = ChoiceForm;
    listElide_ = Choice("hc.settings.listElide", tr("긴 이름 표시"), {tr("확장자를 보존하는 가운데 줄임"), tr("끝 줄임"), tr("가운데 줄임")});
    // 레이블 | 칸 카드의 체크박스 줄은 칸 열에서 시작한다(시안 12차)
    listNameBelow_ = new fm::ui::WrapCheckBox(tr("2줄 보기에서 이름을 아래 줄에 표시"), listCard_); listNameBelow_->setObjectName("hc.settings.listNameBelow"); fm::ui::addFieldRow(ListForm, listNameBelow_);
    listAutoWidth_ = new QSpinBox(listCard_); listAutoWidth_->setObjectName("hc.settings.listAutoWidth"); listAutoWidth_->setRange(100, 4000); listAutoWidth_->setSuffix(tr(" DIP"));
    listAutoPercent_ = new QSpinBox(listCard_); listAutoPercent_->setObjectName("hc.settings.listAutoPercent"); listAutoPercent_->setRange(5, 100); listAutoPercent_->setSuffix("%");
    ListForm = Section(tr("자동 보기 전환"), 0);
    ListForm->addRow(tr("자동: 이 폭보다 좁으면 2줄"), listAutoWidth_); ListForm->addRow(tr("자동: 잘린 이름 비율 이상이면 2줄"), listAutoPercent_);
    // The measurement detail is a tooltip on the board; the card keeps one hint line.
    const auto AutoDetail = tr("표시 중인 목록에서 최대 2,048개 이름을 고르게 측정합니다. 2줄에서 1줄로 복귀할 때는 폭 32 DIP·비율 5%의 안정 구간을 적용합니다.");
    listAutoWidth_->setToolTip(AutoDetail); listAutoPercent_->setToolTip(AutoDetail);
    listScope_ = new QLabel(tr("기본값은 이를 따르는 탭과 새 탭에 적용합니다."), listCard_); listScope_->setWordWrap(true); ListForm->addRow(listScope_);
    useListDefault_ = new QPushButton(tr("현재 탭도 설정 기본값 따르기(&D)"), listCard_); useListDefault_->setObjectName("hc.settings.useListDefault"); useListDefault_->setEnabled(false); ListForm->addRow(useListDefault_);
    connect(useListDefault_, &QPushButton::clicked, this, [this] { resetListModeDraft_ = true; listScope_->setText(tr("적용/확인을 누르면 현재 탭이 설정 기본값을 따릅니다.")); ui.btnApply->setEnabled(true); });
    const auto UpdatePreview = [this, One, Two] {
        fm::filelist::ListAppearance A; A.invertCursor = inverseCursor_->isChecked(); A.invertSelection = inverseSelection_->isChecked(); A.nameBelow = listNameBelow_->isChecked(); A.density = fm::filelist::RowDensity(listDensity_->currentIndex()); A.nameElide = fm::filelist::NameElide(listElide_->currentIndex());
        A.oneLineSeparator = fm::filelist::RecordSeparator(oneLineSeparator_->currentIndex()); A.twoLineSeparator = fm::filelist::RecordSeparator(twoLineSeparator_->currentIndex());
        One->SetAppearance(A, false); Two->SetAppearance(A, true);
    };
    for (auto* C : {oneLineSeparator_, twoLineSeparator_, listDensity_, listElide_}) connect(C, &QComboBox::currentIndexChanged, this, UpdatePreview);
    connect(inverseCursor_, &QCheckBox::toggled, this, UpdatePreview); connect(inverseSelection_, &QCheckBox::toggled, this, UpdatePreview);
    connect(listNameBelow_, &QCheckBox::toggled, this, UpdatePreview); UpdatePreview();
    DisplayRows->insertWidget(0, listCard_);
    thumbnailSettings_ = new hc::ui::ThumbnailSettingsPage(ui.stkOpts);
    // 저장하기 전에도 파일 행을 제품과 같은 글꼴로 확인할 수 있게 한다.
    fontSettings_ = new hc::ui::FontSettingsPage(ui.stkOpts);
    ui.stkOpts->addWidget(fontSettings_);
    fontSettings_->onChanged_ = [this](const QFont& List, const QFont& Caption, int Base, bool Edited) {
        thumbnailSettings_->SetListFont(Caption, Base);
        columnEditor_->SetListFont(List);
        themeSettings_->SetListFont(List);
        if (Edited) ui.btnApply->setEnabled(true);
    };
    auto* Thumbnails = thumbnailSettings_; ui.stkOpts->addWidget(Thumbnails);
    // Keep height-for-width changes in this page from increasing the dialog's minimum height.
    auto* FileColorsScroll = new QScrollArea(ui.stkOpts); FileColorsScroll->setObjectName("hc.settings.fileColorsScroll");
    FileColorsScroll->setWidgetResizable(true); FileColorsScroll->setFrameShape(QFrame::NoFrame);
    fileColors_ = new hc::ui::FileColorRulesPage;
    fileColors_->SetFieldCatalog(hc::columns::PluginFields::Instance().Fields());
    FileColorsScroll->setWidget(fileColors_); ui.stkOpts->addWidget(FileColorsScroll);
    auto* Jobs = Page(tr("파일 작업"), tr("공통 동작과 작업별 기본값을 설정합니다. 변경한 값은 새 작업부터 적용합니다."));
    Jobs->setObjectName("hc.settings.fileOperations");
    auto* JobsTabs = new QTabWidget(Jobs); JobsTabs->setObjectName("hc.settings.fileOperationsTabs"); JobsTabs->setAccessibleName(tr("파일 작업 범주"));
    qobject_cast<QVBoxLayout*>(Jobs->layout())->addWidget(JobsTabs, 1);
    // Each tab owns a viewport so long copy options cannot raise the dialog's
    // minimum height. Create controls in visual order for keyboard navigation.
    const auto JobTab = [JobsTabs](const QString& Title, const QString& Name) {
        auto* Scroll = new QScrollArea(JobsTabs); Scroll->setObjectName(Name);
        Scroll->setWidgetResizable(true); Scroll->setFrameShape(QFrame::NoFrame);
        auto* Body = new QWidget; auto* Rows = new QVBoxLayout(Body);
        Scroll->setWidget(Body); JobsTabs->addTab(Scroll, Title); return Rows;
    };
    // Columns 가 있으면 카드 열(시안 hc-50-settings-13 공통 탭의 아래 두 카드)에 넣고 레이블 열을 160 으로 고정한다.
    const auto JobGroup = [](QVBoxLayout* Rows, const QString& Title, fm::ui::CardColumns* Columns = nullptr, int Column = 0) {
        // Titled card (board Set-06): the title sits in the card header band.
        auto* Card = new fm::ui::Card(Title, Rows->parentWidget()); auto* Form = new QFormLayout(Card);
        Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        if (Columns) fm::ui::setupFixedCardForm(Form); else fm::ui::setupCardForm(Form);
        Rows->setSpacing(fm::ui::cardform::kCardGap);
        if (Columns) Columns->addCard(Column, Card); else Rows->addWidget(Card);
        return Form;
    };
    auto* CommonRows = JobTab(tr("공통"), "hc.settings.fileOperationsCommon");
    auto* FolderForm = JobGroup(CommonRows, tr("하위 폴더 점유 공간 계산"));
    const auto AddFolderCheck = [&](const QString& Text, const char* Key) {
        auto* Check = new QCheckBox(Text, FolderForm->parentWidget()); Check->setObjectName(QString("hc.settings.") + Key);
        FolderForm->addRow(SwitchRow(Check, FolderForm->parentWidget())); return Check;
    };
    AddFolderCheck(tr("Space로 폴더를 선택할 때(&W)"), "folderSizeOnSpace");
    AddFolderCheck(tr("복사·이동·삭제를 시작하기 전에(&B)"), "folderSizeBeforeOperations")
        ->setToolTip(tr("끄면 전체 크기 사전 계산을 생략합니다. 휴지통 삭제와 압축 파일의 순차 읽기에 필요한 항목 확인은 유지합니다."));
    AddFolderCheck(tr("색인 엔진 사용(&E)"), "folderSizeUseEverything");
    auto* FolderMode = new QComboBox(FolderForm->parentWidget()); FolderMode->setObjectName("hc.settings.folderSizeMode");
    FolderMode->addItems({tr("수동: Alt+Shift+Enter"), tr("자동: 로컬 드라이브만"), tr("자동: 모두(네트워크 포함)"), tr("자동: 색인으로만")});
    FolderForm->addRow(tr("자동 계산 범위(&A)"), FolderMode);
    auto* FolderHelp = new QLabel(tr("폴더 안의 파일 크기를 합산해 목록에 표시합니다. 링크·정션의 대상은 따라가지 않습니다.\nUNC·매핑된 네트워크 드라이브·RDP 리디렉션 경로도 수동 계산과 작업 전 집계에 포함하며, ‘자동: 모두’에서는 자동 계산합니다.\n네트워크 폴더는 직접 탐색합니다. 로컬에서 색인을 사용할 수 없으면 직접 계산하며, ‘자동: 색인으로만’에서는 직접 탐색하지 않습니다. 수동 계산 단축키는 키보드 설정에서 변경할 수 있습니다."), FolderForm->parentWidget());
    FolderHelp->setWordWrap(true); FolderForm->addRow(FolderHelp);
    // 시안: 하위 폴더 카드는 전체 폭, 그 아래 진행 표시 · 대기열 카드는 두 열
    auto* CommonColumns = new fm::ui::CardColumns(2, CommonRows->parentWidget()); CommonColumns->setObjectName("hc.settings.fileOperationsCommon.columns");
    CommonRows->addWidget(CommonColumns);
    auto* ProgressForm = JobGroup(CommonRows, tr("진행 표시 · 완료 알림"), CommonColumns, 0);
    auto* Progress = ProgressForm->parentWidget();
    defaultDetailed_ = new QCheckBox(tr("처음 열 때 그래프 보이기"), Progress); defaultDetailed_->setObjectName("hc.settings.jobDetailed"); ProgressForm->addRow(SwitchRow(defaultDetailed_, Progress));
    auto* GraphAxis = new QComboBox(Progress);
    GraphAxis->setObjectName("hc.settings.jobGraphAxis");
    GraphAxis->addItem(tr("진행률 축"), QStringLiteral("progress"));
    GraphAxis->addItem(tr("시간 축 · 최근 60초"), QStringLiteral("time"));
    ProgressForm->addRow(tr("처리 속도 그래프 축"), GraphAxis);
    defaultClose_ = new QCheckBox(tr("완료되면 창 닫기"), Progress); defaultClose_->setObjectName("hc.settings.jobCloseOnSuccess"); ProgressForm->addRow(SwitchRow(defaultClose_, Progress));
    auto* Notification = new QComboBox(Progress); Notification->setObjectName("hc.settings.jobNotification"); Notification->addItems({tr("알리지 않음"), tr("상태 표시줄"), tr("상태 표시줄 · 작업 표시줄"), tr("상태 표시줄 · 작업 표시줄 · 소리")}); ProgressForm->addRow(tr("백그라운드 작업 완료 알림"), Notification);
    auto* ManagerSize = new QComboBox(Progress);
    ManagerSize->setObjectName("hc.settings.jobManagerAutoSize");
    ManagerSize->addItems({tr("자동"), tr("바이트 (B)")});
    ProgressForm->addRow(tr("전송관리자 처리량 단위"), ManagerSize);
    auto* QueueForm = JobGroup(CommonRows, tr("대기열 · 동시 실행"), CommonColumns, 1);
    auto* Queue = QueueForm->parentWidget();
    auto* QueueOrder = new QComboBox(Queue); QueueOrder->setObjectName("hc.settings.queueOrder"); QueueOrder->addItems({tr("새 작업을 마지막에 추가"), tr("새 작업을 처음에 추가")}); QueueForm->addRow(tr("대기열 기본 순서"), QueueOrder);
    auto* Concurrency = new QSpinBox(Queue); Concurrency->setObjectName("hc.settings.jobConcurrency"); Concurrency->setRange(hc::product::jobConcurrencyMin, hc::product::jobConcurrencyMax); QueueForm->addRow(tr("백그라운드 동시 실행 수 기본값"), Concurrency);
    auto* JobsNote = new QLabel(tr("동시 실행 수는 백그라운드 작업에 적용합니다. 경로가 겹치지 않는 전경 작업은 별도로 실행하며, 한도가 가득 차면 백그라운드 전환을 차단합니다. 실행 중인 작업은 중단하지 않습니다."), Queue); JobsNote->setWordWrap(true); QueueForm->addRow(JobsNote);
    CommonRows->addStretch();

    auto* CopyRows = JobTab(tr("복사·이동"), "hc.settings.fileOperationsCopy");
    auto* ConflictForm = JobGroup(CopyRows, tr("같은 이름의 파일"));
    defaultConflict_ = new QComboBox(ConflictForm->parentWidget()); defaultConflict_->addItems({tr("매번 묻기"), tr("덮어쓰기"), tr("건너뛰기")}); defaultConflict_->setObjectName("hc.settings.fileConflict"); ConflictForm->addRow(tr("같은 이름이 있을 때"), defaultConflict_);
    auto* PreserveForm = JobGroup(CopyRows, tr("속성 보존 · 검증"));
    auto* Preserve = PreserveForm->parentWidget();
    defaultMetadata_ = new QCheckBox(tr("파일 속성 및 수정 시각 유지"), Preserve); defaultMetadata_->setObjectName("hc.settings.copyMetadata"); PreserveForm->addRow(defaultMetadata_);
    defaultVerify_ = new QCheckBox(tr("SHA-256 검증 후 게시"), Preserve); defaultVerify_->setObjectName("hc.settings.copyVerify"); PreserveForm->addRow(defaultVerify_);
    defaultAcl_ = new QCheckBox(tr("파일 접근 권한(DACL) 복사"), Preserve); defaultAcl_->setObjectName("hc.settings.copyAcl"); PreserveForm->addRow(defaultAcl_);
    defaultStreams_ = new QCheckBox(tr("파일 대체 데이터 스트림(ADS) 복사"), Preserve); defaultStreams_->setObjectName("hc.settings.copyStreams"); PreserveForm->addRow(defaultStreams_);
    auto* CopyHelp = new QLabel(tr("공급자가 지원하는 옵션만 적용됩니다. DACL·ADS는 파일에 적용하며, 폴더 권한과 링크 보존은 지원하지 않습니다."), Preserve); CopyHelp->setWordWrap(true); PreserveForm->addRow(CopyHelp);
    auto* TransferForm = JobGroup(CopyRows, tr("파일 필터 · 속도 · 쓰기 방식"));
    auto* Transfer = TransferForm->parentWidget();
    defaultPattern_ = new QLineEdit("*", Transfer); defaultPattern_->setObjectName("hc.settings.copyPattern"); TransferForm->addRow(tr("포함할 파일 (* · ? · ; 구분)"), defaultPattern_);
    defaultCopyError_ = new QLabel(tr("파일명 패턴에는 경로·빈 패턴을 넣을 수 없습니다."), Transfer); defaultCopyError_->setObjectName("hc.settings.copyError"); defaultCopyError_->hide(); TransferForm->addRow(defaultCopyError_);
    defaultSpeed_ = new QSpinBox(Transfer); defaultSpeed_->setObjectName("hc.settings.copySpeed"); defaultSpeed_->setRange(0, 1048576); defaultSpeed_->setSuffix(" MiB/s"); defaultSpeed_->setSpecialValueText(tr("제한 없음")); TransferForm->addRow(tr("새 복사·이동의 속도 제한"), defaultSpeed_);
    // 레이블 | 칸 카드의 체크박스 줄과 그 도움말은 칸 열에서 시작한다(시안 12차)
    auto* DelayedWrites = new fm::ui::WrapCheckBox(tr("파일 내용 지연 쓰기"), Transfer); DelayedWrites->setObjectName("hc.settings.delayedFileWrites"); fm::ui::addFieldRow(TransferForm, DelayedWrites);
    auto* DelayedWritesNote = new QLabel(tr("켜면 파일마다 디스크 강제 저장을 생략해 OS 쓰기 캐시를 사용합니다. 전원 장애나 시스템 중단 직후에는 최근에 완료한 파일의 내용이 손실될 수 있습니다. 끄면 파일마다 강제 저장합니다. 새 작업부터 적용됩니다."), Transfer); DelayedWritesNote->setWordWrap(true); fm::ui::addFieldRow(TransferForm, DelayedWritesNote);
    auto* ServerCopy = new fm::ui::WrapCheckBox(tr("같은 서버 안의 복사를 서버에서 처리"), Transfer); ServerCopy->setObjectName("hc.settings.serverSideCopy"); fm::ui::addFieldRow(TransferForm, ServerCopy);
    auto* ServerCopyNote = new QLabel(tr("켜면 같은 파일 서버의 공유 폴더 사이에서 파일 내용을 이 컴퓨터로 내려받지 않고 서버가 직접 복사합니다. 서버가 지원하지 않거나 SHA-256 검증·속도 제한을 사용하는 작업은 기존 방식으로 복사합니다."), Transfer); ServerCopyNote->setWordWrap(true); fm::ui::addFieldRow(TransferForm, ServerCopyNote);
    CopyRows->addStretch();

    auto* RenameRows = JobTab(tr("이름 변경"), "hc.settings.fileOperationsRename");
    auto* RenameForm = JobGroup(RenameRows, tr("이름 변경 시작"));
    auto* Rename = RenameForm->parentWidget();
    auto* RenameDialog = new QCheckBox(tr("이름 변경 키를 눌렀을 때 별도 대화상자 표시"), Rename);
    RenameDialog->setObjectName("hc.settings.renameInDialog"); RenameForm->addRow(RenameDialog);
    auto* RenameExtension = new QCheckBox(tr("이름 변경을 시작할 때 확장자까지 기본 선택"), Rename);
    RenameExtension->setObjectName("hc.settings.renameSelectExtension"); RenameForm->addRow(RenameExtension);
    auto* RenameClick = new QCheckBox(tr("같은 파일 이름을 천천히 두 번 클릭하여 이름 변경"), Rename);
    RenameClick->setObjectName("hc.settings.renameOnSlowClick"); RenameForm->addRow(RenameClick);
    RenameClick->setToolTip(tr("더블클릭은 파일·폴더를 엽니다. 끄면 이름 변경 키와 명령으로만 이름 변경을 시작합니다."));
    auto* RenameNote = new QLabel(tr("대화상자 표시를 끄면 목록 안에서 이름을 변경합니다. 마지막 점(.) 뒤를 확장자로 구분합니다.\n목록 편집 중 이름 변경 단축키를 다시 누르면 전체 이름과 확장자를 제외한 이름 선택이 전환됩니다. 위·아래 화살표는 변경을 완료한 뒤 이전·다음 항목을 편집하며, Esc는 편집을 취소합니다."), Rename);
    RenameNote->setWordWrap(true); RenameForm->addRow(RenameNote); RenameRows->addStretch();

    auto* DeleteRows = JobTab(tr("삭제"), "hc.settings.fileOperationsDelete");
    auto* DeleteForm = JobGroup(DeleteRows, tr("휴지통 · 영구 삭제"));
    auto* Delete = DeleteForm->parentWidget();
    auto* RecycleDefault = new QCheckBox(tr("삭제할 때 휴지통을 기본 선택"), Delete); RecycleDefault->setObjectName("hc.settings.recycleDefault"); DeleteForm->addRow(RecycleDefault);
    auto* IncrementalDelete = new QCheckBox(tr("파일 목록을 확인하는 중에도 삭제 시작(&L)"), Delete);
    IncrementalDelete->setObjectName("hc.settings.deleteWhileListing"); DeleteForm->addRow(IncrementalDelete);
    IncrementalDelete->setToolTip(tr("기본값은 켜짐입니다. 확인한 파일부터 처리하며, 전체 목록 확인이 끝나기 전까지 총개수는 집계 중으로 표시합니다.\n이 옵션을 끄고 사전 크기 계산을 켠 경우에만 전체 목록 확인 후 삭제합니다. 휴지통 삭제는 복원 구조를 유지하도록 선택 항목별로 확인 후 이동합니다.\n압축 파일 내부는 압축 파일을 갱신하는 일괄 작업으로 처리합니다."));
    auto* DeleteNote = new QLabel(tr("휴지통을 지원하지 않는 위치는 영구 삭제를 직접 선택해야 합니다."), Delete); DeleteNote->setWordWrap(true); DeleteForm->addRow(DeleteNote);
    auto* BinForm = JobGroup(DeleteRows, tr("휴지통 폴더")); auto* Bin = BinForm->parentWidget();
    auto* BinView = new QCheckBox(tr("$Recycle.Bin 폴더를 원래 파일 이름으로 보기"), Bin); BinView->setObjectName("hc.settings.recycleView"); BinForm->addRow(BinView);
    BinView->setToolTip(tr("끄면 디스크에 저장된 이름($R…, $I…)을 그대로 보입니다. 이미 연 탭은 새로 고치면 바뀝니다."));
    auto* BinMenu = new QCheckBox(tr("위치 메뉴에 휴지통 표시"), Bin); BinMenu->setObjectName("hc.settings.recycleLocationMenu"); BinForm->addRow(BinMenu);
    auto* BinFavorite = new QComboBox(Bin); BinFavorite->setObjectName("hc.settings.recycleFavorite");
    BinFavorite->addItem(tr("모든 드라이브"), "all"); BinFavorite->addItem(tr("현재 드라이브"), "drive"); BinForm->addRow(tr("즐겨찾기의 '휴지통'"), BinFavorite);
    auto* BinConflict = new QComboBox(Bin); BinConflict->setObjectName("hc.settings.recycleConflict"); hc::ui::FillRecycleConflicts(BinConflict, {});
    BinForm->addRow(tr("복원할 위치에 같은 이름이 있으면"), BinConflict);
    DeleteRows->addStretch();
    auto* CompanionRows = JobTab(tr("딸린 파일"), "hc.settings.companions.page");
    auto* CompanionForm = JobGroup(CompanionRows, tr("딸린 파일 (사이드카) 함께 처리"));
    auto* CompanionCard = CompanionForm->parentWidget();
    const auto Changed = [this] { ui.btnApply->setEnabled(true); };
    const auto CheckCompanion = [this, CompanionCard, Changed](const QString& Key, const QString& Caption) {
        auto* Check = new QCheckBox(Caption, CompanionCard);
        Check->setObjectName("hc.settings.companions." + Key);
        Check->setProperty("hc.settings.aliases", QStringList{tr("사이드카"), "sidecar"});
        connect(Check,&QCheckBox::toggled,this,Changed);
        return Check;
    };
    auto* CompanionActions = new QHBoxLayout;
    CompanionActions->addWidget(CheckCompanion("copy",tr("복사")));
    CompanionActions->addWidget(CheckCompanion("move",tr("이동")));
    CompanionActions->addWidget(CheckCompanion("rename",tr("이름 바꾸기")));
    CompanionActions->addWidget(CheckCompanion("delete",tr("삭제")));
    CompanionActions->addStretch();
    CompanionForm->addRow(tr("함께 처리할 작업"),CompanionActions);
    auto* Table = new QGridLayout;
    Table->setColumnStretch(1,1);
    Table->setHorizontalSpacing(20);
    Table->setVerticalSpacing(8);
    Table->addWidget(new QLabel(tr("묶음")),0,0);
    Table->addWidget(new QLabel(tr("확장자")),0,1);
    Table->addWidget(new QLabel(tr("사용")),0,2);
    const auto GroupRow = [&](int Row, const QString& Key, const QString& Name, const QString& Extensions) {
        Table->addWidget(new QLabel(Name),Row,0);
        auto* Description = new QLabel(Extensions);
        Description->setWordWrap(true);
        Table->addWidget(Description,Row,1);
        auto* Check = CheckCompanion(Key,{});
        Check->setAccessibleName(Name);
        Table->addWidget(Check,Row,2,Qt::AlignHCenter);
    };
    GroupRow(1,"photoEdit",tr("사진 편집 정보"),".xmp · .aae · .dop · .pp3 · .thm");
    GroupRow(2,"subtitle",tr("자막 · 작품 정보"),".srt · .ass · .smi · .vtt · .sub/.idx · .nfo");
    GroupRow(3,"lyrics",tr("가사"),".lrc");
    GroupRow(4,"cue",tr("큐 시트"),tr(".cue (이름을 바꿔도 안의 FILE 줄은 고치지 않음)"));
    GroupRow(5,"rawJpeg",tr("RAW + JPEG 짝"),tr("같은 이름의 .jpg ↔ .cr3 · .arw · .nef · .dng"));
    CompanionForm->addRow(Table);
    auto* Custom = new QLineEdit(CompanionCard);
    Custom->setObjectName("hc.settings.companions.custom");
    Custom->setAccessibleName(tr("사용자 묶음 확장자"));
    Custom->setPlaceholderText(tr("확장자를 쉼표로 구분하세요"));
    Custom->setMaxLength(256);
    Custom->hide();
    connect(Custom,&QLineEdit::textChanged,this,Changed);
    auto* AddGroup = new QPushButton(tr("+ 묶음 추가"),CompanionCard);
    AddGroup->setFlat(true);
    connect(AddGroup,&QPushButton::clicked,this,[Custom] { Custom->show(); Custom->setFocus(); });
    auto* CustomRow = new QHBoxLayout;
    CustomRow->addWidget(Custom,1);
    CustomRow->addStretch();
    CustomRow->addWidget(AddGroup);
    CompanionForm->addRow(CustomRow);
    const auto ChoiceCompanion = [this,CompanionCard,CompanionForm,Changed](QString Key,QString Caption) {
        auto* Choice = new QComboBox(CompanionCard);
        Choice->setObjectName("hc.settings.companions."+Key);
        Choice->setMinimumWidth(340);
        connect(Choice,&QComboBox::currentIndexChanged,this,Changed);
        CompanionForm->addRow(Caption,Choice);
        return Choice;
    };
    auto* Match = ChoiceCompanion("match",tr("이름 맞춤"));
    Match->addItem(tr("a.xmp · a.png.xmp · 언어 접미사(a.ko.srt) 모두"),"all");
    Match->addItem(tr("확장자 바꾸기 (a.xmp)"),"stem");
    Match->addItem(tr("확장자 덧붙이기 (a.png.xmp)"),"appended");
    auto* Sharing = ChoiceCompanion("shared",tr("다른 파일과 함께 쓰는 딸린 파일"));
    Sharing->addItem(tr("복사는 함께, 이동·이름 바꾸기·삭제는 남기고 알림"),"copyOnly");
    Sharing->addItem(tr("모든 작업에서 남기고 알림"),"leave");
    auto* HelpCompanion = new QLabel(tr("HC 의 모든 파일 작업(F5 복사 · F6 이동 · F8 삭제 · 이름 바꾸기 · 일괄 이름 바꾸기 · 정리 규칙 · 스크립트)에 적용됩니다. 확인 창에 “딸린 파일 N개”를 따로 보이고, 그 자리에서 이번 작업만 끌 수 있습니다. 주 파일 이름이 충돌로 <b>a (2).png</b>가 되면 딸린 파일도 <b>a (2).xmp</b>가 됩니다."),CompanionCard);
    HelpCompanion->setWordWrap(true);
    CompanionForm->addRow(HelpCompanion);
    CompanionRows->addStretch();
    auto* Laboratory = Page(tr("실험실"), tr("실험적인 기능을 선택합니다. 적용 시점은 각 항목의 설명을 확인하세요."));
    Laboratory->setObjectName("hc.settings.laboratory");
    auto* LabScroll = new QScrollArea(Laboratory);
    LabScroll->setWidgetResizable(true); LabScroll->setFrameShape(QFrame::NoFrame);
    Laboratory->layout()->addWidget(LabScroll);
    auto* LabBody = new QWidget;
    LabScroll->setWidget(LabBody);
    auto* LabRows = new QVBoxLayout(LabBody);
    LabRows->setContentsMargins(0, 0, 0, 0);
    auto* CacheCard = new fm::ui::Card(LabBody);
    CacheCard->setObjectName("hc.settings.columnCacheCard");
    CacheCard->setFont(fm::style::pixelFont(font(), 13));
    LabRows->addWidget(CacheCard);
    auto* CacheGrid = new QGridLayout(CacheCard);
    CacheGrid->setColumnStretch(2, 1);
    const auto Label = [CacheCard, CacheGrid](int Row, int Column, int Span, const QString& Text, int Px, bool Bold = false) {
        auto* TextLabel = new QLabel(Text, CacheCard);
        TextLabel->setWordWrap(Column > 1 || Span > 1);
        TextLabel->setFont(fm::style::pixelFont(CacheCard->font(), Px, Bold ? QFont::DemiBold : QFont::Normal));
        CacheGrid->addWidget(TextLabel, Row, Column, 1, Span);
        return TextLabel;
    };
    Label(0, 0, 4, tr("열 값 캐시 · 정렬"), 13, true);
    const auto CacheChoice = [this, CacheCard, CacheGrid, Label](int Row, const QString& Key, const QString& Title,
        const QList<QPair<QString, int>>& Choices, const QString& Help) {
        Label(Row, 0, 1, Title, 12, true);
        auto* Combo = new QComboBox(CacheCard);
        Combo->setObjectName("hc.settings." + Key); Combo->setAccessibleName(Title);
        for (const auto& [Name, Data] : Choices) Combo->addItem(Name, Data);
        Combo->setMinimumWidth(150);
        CacheGrid->addWidget(Combo, Row, 1);
        Label(Row, 2, 2, Help, 12);
        connect(Combo, &QComboBox::currentIndexChanged, this, [this] { ui.btnApply->setEnabled(true); });
    };
    CacheChoice(1, "columnValueCacheMinutes", tr("메모리 캐시 유지 시간"),
        {{tr("1분"), 1}, {tr("5분"), 5}, {tr("10분"), 10}, {tr("30분"), 30}, {tr("1시간"), 60}, {tr("HC 를 닫을 때까지"), 0}},
        tr("마지막으로 쓴 뒤 · 1분 · 5분 · 10분 · 30분 · 1시간 · HC 를 닫을 때까지"));
    CacheChoice(2, "columnValueCacheMaxMB", tr("메모리 상한"),
        {{"64 MB", 64}, {"128 MB", 128}, {"256 MB", 256}, {"512 MB", 512}, {"1 GB", 1024}},
        tr("안전장치 · 넘으면 오래 안 쓴 값부터 비움 · 64 MB ~ 1 GB"));
    Label(3, 0, 1, tr("사용 중"), 12, true);
    auto* Meter = new QProgressBar(CacheCard);
    Meter->setTextVisible(false); Meter->setFixedHeight(8); CacheGrid->addWidget(Meter, 3, 1);
    auto* Usage = Label(3, 2, 1, {}, 12);
    auto* Empty = new QPushButton(tr("비우기"), CacheCard);
    Empty->setObjectName("hc.settings.clearColumnCache"); CacheGrid->addWidget(Empty, 3, 3);
    const auto UpdateUsage = [Meter, Usage] {
        const auto& Cache = hc::columns::ValueCache::Shared();
        Meter->setRange(0, int(Cache.Limit())); Meter->setValue(int(Cache.Used()));
        Usage->setText(tr("%1 MB · 값 %2개 · 모든 패널 · 탭 공용").arg(Cache.Used() / (1024 * 1024)).arg(QLocale().toString(Cache.Count())));
    };
    connect(Empty, &QPushButton::clicked, CacheCard, [UpdateUsage] { hc::columns::ValueCache::Shared().Clear(); UpdateUsage(); });
    auto* UsageTimer = new QTimer(CacheCard);
    connect(UsageTimer, &QTimer::timeout, CacheCard, UpdateUsage);
    UsageTimer->start(1000); UpdateUsage();
    CacheChoice(4, "columnSortApplyMs", tr("정렬 반영 간격"),
        {{tr("0.5초"), 500}, {tr("1초"), 1000}, {tr("2초"), 2000}, {tr("다 모은 뒤 한 번"), 0}},
        tr("0.5초 · 1초 · 2초 · 다 모은 뒤 한 번"));
    Label(5, 0, 1, tr("2차 캐시"), 12, true);
    auto* TagHint = Label(5, 1, 2, tr("태그 값은 meta.db 에 남아 폴더를 다시 열어도 바로 정렬됩니다"), 12);
    auto* TagLink = new QPushButton(tr("태그 관리 › 캐시"), CacheCard);
    TagLink->setFlat(true);
    TagLink->setObjectName("hc.settings.tags.link");
    CacheGrid->addWidget(TagLink, 5, 3);
    Label(6, 0, 4, tr("조회 열(태그 · WDX · Lua · 이미지 · 버전 …)로 정렬하면 이미 아는 값과 열의 기본값으로 곧바로 정렬해 보이고, 나머지 값은 작업 스레드에서 모아 순서를 고쳐 갑니다. 폴더 크기(행 수)와 상관없이 정렬합니다. 캐시 값은 파일 크기 · 수정 시각이 읽을 때와 같을 때만 씁니다. 값 개수가 아니라 시간으로 비우며, 메모리 상한은 큰 폴더를 오래 훑을 때를 위한 안전장치입니다. 바꾼 값은 적용하면 바로 반영됩니다."), 12);
    auto* TagCard = new fm::ui::Card(LabBody);
    hc::tag::BindScreenFont(TagCard, 13);
    auto* TagRows = new QVBoxLayout(TagCard);
    auto* EnableTags = new QCheckBox(tr("태그 플러그인 · 편집기"), TagCard);
    EnableTags->setObjectName("hc.settings.tags.enabled");
    EnableTags->setProperty("hc.settings.aliases", QStringList{"HyperTag", "tag editor", "metadata"});
    TagRows->addWidget(EnableTags);
    auto* TagNote = new QLabel(tr("오디오 · 사진 · 동영상 태그를 열과 이름 바꾸기 마스크에서 읽고, 태그 편집기와 빠른 편집에서 수정해 저장합니다."), TagCard);
    hc::tag::BindScreenFont(TagNote, 12);
    TagNote->setWordWrap(true);
    TagRows->addWidget(TagNote);
    LabRows->addWidget(TagCard);

    auto* TagPage = Page(tr("태그 관리"), tr("태그 플러그인(읽기·쓰기 엔진), 메타데이터 캐시, 온라인 서비스 자격 증명, 빠른 편집, 만화 정보를 설정합니다."));
    TagPage->setObjectName("hc.settings.tags.page");
    const auto LinkBanner = [](QWidget* Parent, const QString& Name, const QString& Message, const QString& Action) {
        auto* Banner = new fm::ui::Banner(Parent);
        // Banner의 본문은 이름 없는 QLabel이고 별도의 상세 설명은 bannerDetail이다.
        auto* Link = Banner->findChild<QLabel*>(QStringLiteral(""), Qt::FindDirectChildrenOnly);
        Link->setObjectName(Name);
        Link->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        Link->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        Link->setFocusPolicy(Qt::TabFocus);
        const auto Prefix = Message + QStringLiteral(" · ");
        // QLabel은 첫 Tab에서 본문에만 초점을 둔다. 한 줄에 하나인 링크를 바로 선택해 Enter로 연다.
        const auto SelectAction = [Link, Start = Prefix.size(), Length = Action.size()] {
            Link->setSelection(int(Start), int(Length));
        };
        connect(qApp, &QApplication::focusChanged, Link, [Link, SelectAction](QWidget*, QWidget* Current) {
            if (Current == Link) SelectAction();
        });
        const auto Refresh = [Banner, Link, Prefix, Action, SelectAction] {
            const auto Color = fm::style::themeColorsFor(Banner).isDark() ? "#93B8F2" : "#2F63BD";
            Banner->setText(QStringLiteral("%1<a href=\"settings\" style=\"color:%2; text-decoration:underline\">%3</a>")
                .arg(Prefix.toHtmlEscaped(), Color, Action.toHtmlEscaped()));
            if (Link->hasFocus()) SelectAction();
        };
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Banner, Refresh);
        Refresh();
        Parent->layout()->addWidget(Banner);
        return Link;
    };
    auto* EnableLink = LinkBanner(TagPage, "hc.settings.tags.enableLink",
        tr("태그 플러그인이 꺼져 있습니다"), tr("실험실에서 켜기"));
    auto* TagTabs = new hc::tag::TagSettingsPage(TagPage);
    auto* TagGeneral = new QWidget(TagTabs);
    auto* TagGeneralRows = new QVBoxLayout(TagGeneral);
    auto* CompanionLink = LinkBanner(TagGeneral, "hc.settings.tags.companionsLink",
        tr("딸린 파일 함께 처리는 파일 작업 설정에 있습니다"), tr("열기"));
    TagGeneralRows->setSpacing(10);
    TagPage->layout()->addWidget(TagTabs);
    auto* TagScroll = new QScrollArea(TagTabs);
    TagScroll->setWidgetResizable(true);
    TagScroll->setFrameShape(QFrame::NoFrame);
    TagTabs->addTab(TagScroll, tr("캐시"));
    TagTabs->Build(TagGeneral);
    connect(TagTabs,&hc::tag::TagSettingsPage::edited,this,[this]{ui.btnApply->setEnabled(true);});
    connect(TagTabs, &hc::tag::TagSettingsPage::keyboardRequested, this, [this] { search_->SelectPage(keyboardSettings_); });
    connect(TagTabs, &hc::tag::TagSettingsPage::pluginsRequested, this, [this] { search_->SelectPage(ui.pgPluginManage); });
    auto* TagBody = new QWidget;
    TagScroll->setWidget(TagBody);
    auto* BodyRows = new QVBoxLayout(TagBody);
    auto* DiskCard = new fm::ui::Card(TagBody);
    hc::tag::BindScreenFont(DiskCard, 13);
    BodyRows->addWidget(DiskCard);
    BodyRows->addStretch();
    auto* DiskGrid = new QGridLayout(DiskCard);
    DiskGrid->setContentsMargins(16, 16, 16, 16);
    DiskGrid->setVerticalSpacing(14);
    DiskGrid->setHorizontalSpacing(16);
    DiskGrid->setColumnStretch(1, 1);
    auto* DiskTitle = new QLabel(tr("메타데이터 캐시"), DiskCard);
    hc::tag::BindScreenFont(DiskTitle, 13, QFont::DemiBold);
    DiskGrid->addWidget(DiskTitle, 0, 0, 1, 2);
    const auto AddRow = [DiskCard, DiskGrid](int Row, const QString& Title, QWidget* Control, const QString& Description) {
        auto* Caption = new QLabel(Title, DiskCard);
        Caption->setBuddy(Control);
        DiskGrid->addWidget(Caption, Row, 0);
        // Align only the captions. Each description follows its own control.
        auto* Line = new QHBoxLayout;
        Line->setSpacing(12);
        Line->addWidget(Control, 1);
        auto* Help = new QLabel(Description, DiskCard);
        Help->setObjectName("hc.settings.tags.help");
        hc::tag::BindScreenFont(Help, 12);
        Help->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        Help->setWordWrap(true);
        Line->addWidget(Help, 0, Qt::AlignVCenter);
        DiskGrid->addLayout(Line, Row, 1);
    };
    const auto MetaDir = QDir(hc::settings::Paths().directory_).filePath("meta");
    const auto Location = [MetaDir, DiskCard](const QString& Name) {
        auto* Path = new QLineEdit(QDir::toNativeSeparators(QDir(MetaDir).filePath(Name)), DiskCard);
        Path->setReadOnly(true);
        Path->setMaximumWidth(340);
        hc::theme::BindCodeFont(Path);
        Path->setToolTip(Path->text());
        return Path;
    };
    AddRow(1, tr("위치"), Location("meta.db"), tr("설정 폴더(HyperCommander.json 이 있는 폴더) 아래"));
    AddRow(2, tr("되돌리기 기록"), Location("journal.db"), tr("같은 폴더 · 캐시 비우기로 지워지지 않음"));
    const auto TagChoice = [this, DiskCard](const QString& Key) {
        auto* Combo = new QComboBox(DiskCard);
        Combo->setObjectName("hc.settings.tags." + Key);
        Combo->setFixedWidth(120);
        connect(Combo, &QComboBox::currentIndexChanged, this, [this] { ui.btnApply->setEnabled(true); });
        return Combo;
    };
    auto* Capacity = TagChoice("maxBytes");
    for (const int MB : {256, 512, 1024, 2048, 4096})
        Capacity->addItem(MB < 1024 ? tr("%1 MB").arg(MB) : tr("%1 GB").arg(MB/1024), qint64(MB) << 20);
    Capacity->setProperty("hc.settings.aliases", QStringList{"meta.db", "metadata cache", "tag cache", tr("태그 캐시")});
    AddRow(3, tr("크기 상한"), Capacity, tr("넘으면 오래 안 본 항목부터 정리"));
    DiskGrid->addWidget(new QLabel(tr("크기"),DiskCard),4,0);
    auto* UsageRow = new QHBoxLayout;
    UsageRow->setSpacing(10);
    auto* DiskMeter = new QProgressBar(DiskCard);
    DiskMeter->setObjectName("hc.settings.tags.meter");
    DiskMeter->setAccessibleName(tr("태그 캐시 사용률"));
    DiskMeter->setRange(0,1000);
    DiskMeter->setTextVisible(false);
    DiskMeter->setMaximumWidth(220);
    DiskMeter->setFixedHeight(8);
    DiskMeter->setValue(0);
    UsageRow->addWidget(DiskMeter,1);
    auto* DiskUsage = new QLabel(tr("확인 중…"),DiskCard);
    DiskUsage->setObjectName("hc.settings.tags.usage");
    UsageRow->addWidget(DiskUsage);
    UsageRow->addStretch();
    DiskGrid->addLayout(UsageRow,4,1);
    connect(ui.stkOpts, &QStackedWidget::currentChanged, this, [this, TagPage](int Index) {
        if (ui.stkOpts->widget(Index) == TagPage) refreshTagCacheUsage();
    });
    connect(Capacity, &QComboBox::currentIndexChanged, this, [this, TagPage] {
        if (ui.stkOpts->currentWidget() == TagPage) refreshTagCacheUsage();
    });
    const auto ArtworkTitle = tr("아트워크 축소본 저장 (256 px)");
    auto* Artwork = new QCheckBox(DiskCard);
    Artwork->setObjectName("hc.settings.tags.artwork256");
    Artwork->setAccessibleName(ArtworkTitle);
    const auto ArtworkHelp = tr("끄면 새 축소본을 저장하지 않고 기존 축소본은 다음 정리 때 지웁니다.");
    Artwork->setAccessibleDescription(ArtworkHelp);
    Artwork->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    AddRow(5, ArtworkTitle, Artwork, ArtworkHelp);
    connect(Artwork, &QCheckBox::toggled, this, [this] { ui.btnApply->setEnabled(true); });
    const auto Period = [TagChoice](const QString& Key) {
        auto* Combo = TagChoice(Key);
        for (const int Days : {7, 30, 90, 0}) Combo->addItem(Days ? tr("%1일").arg(Days) : tr("지우지 않음"), qint64(Days));
        return Combo;
    };
    AddRow(6, tr("찾을 수 없는 항목 보존 기간"), Period("missingDays"), tr("7일 · 30일 · 90일 · 지우지 않음"));
    AddRow(7, tr("연결되지 않은 볼륨 항목 보존 기간"), Period("offlineVolumeDays"), tr("다른 PC · 분리한 USB"));
    auto* Actions = new QHBoxLayout;
    Actions->setSpacing(8);
    connect(TagTabs, &hc::tag::TagSettingsPage::noticesRequested, this, [this] {
        const auto Path = QDir(QCoreApplication::applicationDirPath()).filePath("Licenses/HyperTag/NOTICE.txt");
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(Path)))
            hc::ui::MessageDialog::warning(this, tr("오픈소스 고지"), tr("고지 파일을 열 수 없습니다.\n%1").arg(Path));
    });
    auto* VerifyStatus = new QLabel(DiskCard);
    VerifyStatus->setObjectName("hc.settings.tags.result");
    hc::tag::BindScreenFont(VerifyStatus, 12);
    VerifyStatus->setWordWrap(true);
    Actions->addWidget(VerifyStatus,1);
    auto* Verify = new QPushButton(tr("지금 검증"),DiskCard);
    Verify->setObjectName("hc.settings.tags.verify");
    Verify->setToolTip(tr("저장된 보존 기간과 크기 상한으로 캐시를 지금 정리합니다."));
    connect(Verify, &QPushButton::clicked, this, &QMainOpts::verifyTagCache);
    Actions->addWidget(Verify);
    auto* ClearTags = new QPushButton(tr("캐시 비우기"), DiskCard);
    ClearTags->setObjectName("hc.settings.tags.clear");
    ClearTags->setCheckable(true);
    ClearTags->setToolTip(tr("적용 또는 확인을 누르면 태그 캐시만 비웁니다."));
    connect(ClearTags, &QPushButton::toggled, this, [this, ClearTags](bool Pending) {
        ClearTags->setText(Pending ? tr("적용할 때 비우기 · 취소") : tr("캐시 비우기"));
        ui.btnApply->setEnabled(true);
    });
    Actions->addWidget(ClearTags);
    auto* OpenFolder = new QPushButton(tr("폴더 열기"), DiskCard);
    connect(OpenFolder, &QPushButton::clicked, this, [this, MetaDir] {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(QDir(MetaDir).exists() ? MetaDir : hc::settings::Paths().directory_)))
            hc::ui::MessageDialog::warning(this, tr("태그 관리"), tr("캐시 폴더를 열 수 없습니다."));
    });
    Actions->addWidget(OpenFolder);
    DiskGrid->addLayout(Actions, 8, 0, 1, 2);
    auto* RecoveryCard = new fm::ui::Card(Laboratory); auto* RecoveryLayout = new QVBoxLayout(RecoveryCard);
    auto* EnableRecovery = new QCheckBox(tr("작업 복구"), RecoveryCard); EnableRecovery->setObjectName("hc.settings.enableJobRecovery"); RecoveryLayout->addWidget(EnableRecovery);
    auto* RecoveryNote = new QLabel(tr("기본값은 꺼짐입니다. 켜면 작업 결과와 파일 쓰기 단계를 저장하고, 비정상 종료 후 다시 실행할 때 중단된 쓰기를 확인하고 기존 대상 파일을 복원합니다.\n끄면 새 작업의 복구 기록과 재실행 후 작업 이력을 저장하지 않습니다. 현재 세션의 진행률·결과·실행 취소는 유지됩니다. 압축 해제를 중단 위치부터 자동으로 이어가는 기능은 아닙니다.\n덮어쓰기 도중 종료되면 기존 파일이 .hc-backup-* 이름으로 남을 수 있으며, 수동 확인과 복원이 필요합니다.\n변경은 새 작업부터 적용합니다. 이전 기록은 삭제하지 않으며, 켠 상태로 다시 실행하면 확인할 수 있습니다."), RecoveryCard); RecoveryNote->setWordWrap(true); RecoveryLayout->addWidget(RecoveryNote);
    // 기록이 쌓이는 곳(FileJobService::JournalDirectory): 저장 위치 · 파일 이름 · 지금 사용량. 사용량은 설정 창을 열 때 센다.
    const auto JournalDir = QDir::toNativeSeparators(hc::operations::FileJobService::JournalDirectory());
    const auto JournalUsage = [JournalDir](const QStringList& Patterns) {
        int Files = 0; qint64 Bytes = 0;
        for (const auto& Info : QDir(JournalDir).entryInfoList(Patterns, QDir::Files | QDir::Hidden)) { ++Files; Bytes += Info.size(); }
        return std::pair{Files, Bytes};
    };
    const auto FactGrid = [](QVBoxLayout* Layout) {
        auto* Grid = new QGridLayout; Grid->setHorizontalSpacing(16); Grid->setVerticalSpacing(8); Grid->setColumnStretch(1, 1);
        Layout->addLayout(Grid); return Grid;
    };
    const auto AddFact = [](QGridLayout* Grid, int Row, QWidget* Card, const QString& Caption, QWidget* Value, const QString& Name) {
        auto* Label = new QLabel(Caption, Card); Label->setBuddy(Value);
        Value->setObjectName(Name);
        Grid->addWidget(Label, Row, 0, Qt::AlignLeft | Qt::AlignVCenter); Grid->addWidget(Value, Row, 1);
    };
    const auto FactText = [](QWidget* Card, const QString& Text) {
        // '<작업 ID>' 를 태그로 읽지 않게 일반 글자로 둔다.
        auto* Label = new QLabel(Card); Label->setTextFormat(Qt::PlainText); Label->setText(Text);
        Label->setWordWrap(true); Label->setTextInteractionFlags(Qt::TextSelectableByMouse); return Label;
    };
    auto* RecoveryFacts = FactGrid(RecoveryLayout);
    auto* JournalLine = new QWidget(RecoveryCard); auto* JournalRow = new QHBoxLayout(JournalLine);
    JournalRow->setContentsMargins(0, 0, 0, 0); JournalRow->setSpacing(8);
    auto* JournalPath = new QLineEdit(JournalDir, JournalLine); JournalPath->setReadOnly(true); JournalPath->setToolTip(JournalDir);
    JournalPath->setObjectName("hc.settings.jobJournal.path"); hc::theme::BindCodeFont(JournalPath);
    auto* OpenJournal = new QPushButton(tr("폴더 열기"), JournalLine); OpenJournal->setObjectName("hc.settings.jobJournal.open");
    connect(OpenJournal, &QPushButton::clicked, this, [this, JournalDir] {
        if (!QDir(JournalDir).exists() || !QDesktopServices::openUrl(QUrl::fromLocalFile(JournalDir)))
            hc::ui::MessageDialog::information(this, tr("작업 복구"), tr("아직 기록 폴더가 없습니다. 작업 복구를 켜고 파일 작업을 실행하면 만들어집니다.\n%1").arg(JournalDir));
    });
    JournalRow->addWidget(JournalPath, 1); JournalRow->addWidget(OpenJournal);
    AddFact(RecoveryFacts, 0, RecoveryCard, tr("저장 위치"), JournalLine, "hc.settings.jobJournal.location");
    AddFact(RecoveryFacts, 1, RecoveryCard, tr("파일"), FactText(RecoveryCard,
        tr("작업마다 hc-job-<작업 ID>.json(작업 상태·결과) · .items(항목별 결과) · -writes.items(파일 쓰기 단계), 답을 기다리는 확인 요청은 .hold")),
        "hc.settings.jobJournal.files");
    const auto [JournalFiles, JournalBytes] = JournalUsage({"hc-job-*"});
    const auto [JobRecords, JobRecordBytes] = JournalUsage({"hc-job-*.json"});
    AddFact(RecoveryFacts, 2, RecoveryCard, tr("사용량"), FactText(RecoveryCard, JournalFiles
        ? tr("작업 %1개 · 파일 %2개 · %3").arg(JobRecords).arg(JournalFiles).arg(hc::index::DataSizeText(JournalBytes))
        : tr("기록 없음")), "hc.settings.jobJournal.usage");
    LabRows->addWidget(RecoveryCard);
    auto* ProgressCard = new fm::ui::Card(Laboratory); auto* ProgressLayout = new QVBoxLayout(ProgressCard);
    auto* SaveProgress = new QCheckBox(tr("진행률 저장"), ProgressCard); SaveProgress->setObjectName("hc.settings.saveJobProgress"); ProgressLayout->addWidget(SaveProgress);
    auto* ProgressNote = new QLabel(tr("작업 중 처리량과 현재 파일의 진행 위치를 디스크에 저장합니다. 기본값은 꺼짐이며, 켜면 반복 저장으로 작업 속도가 낮아질 수 있습니다.\n작업 복구가 켜져 있을 때 사용할 수 있습니다. 진행률 저장을 꺼도 복구에 필요한 작업 결과·파일 쓰기 단계는 저장합니다. 실시간 화면 갱신은 두 설정과 관계없이 유지됩니다."), ProgressCard);
    connect(EnableRecovery, &QCheckBox::toggled, SaveProgress, &QCheckBox::setEnabled);
    ProgressNote->setWordWrap(true); ProgressLayout->addWidget(ProgressNote);
    // 진행률은 따로 파일을 두지 않고 작업 복구 기록(.json) 안에 함께 쓴다.
    auto* ProgressFacts = FactGrid(ProgressLayout);
    AddFact(ProgressFacts, 0, ProgressCard, tr("저장 위치"), FactText(ProgressCard,
        tr("작업 복구와 같은 폴더의 hc-job-<작업 ID>.json 안(처리량 · 현재 파일 위치)")), "hc.settings.jobProgress.location");
    AddFact(ProgressFacts, 1, ProgressCard, tr("사용량"), FactText(ProgressCard, JobRecords
        ? tr("작업 기록(.json) %1개 · %2").arg(JobRecords).arg(hc::index::DataSizeText(JobRecordBytes))
        : tr("기록 없음")), "hc.settings.jobProgress.usage");
    LabRows->addWidget(ProgressCard);
    auto* DetailsCard = new fm::ui::Card(Laboratory); auto* DetailsLayout = new QVBoxLayout(DetailsCard);
    auto* ShowDetails = new QCheckBox(tr("상세 기록 보이기"), DetailsCard); ShowDetails->setObjectName("hc.settings.showJobDetails"); DetailsLayout->addWidget(ShowDetails);
    auto* DetailsNote = new QLabel(tr("작업 진행 창에 파일별 처리 결과와 진단 기록을 표시합니다. 기본값은 꺼짐입니다. 오류 안내와 확인·암호 입력 요청은 이 설정과 관계없이 표시합니다. 작업 복구·진행률 저장과 독립적으로 사용합니다."), DetailsCard);
    DetailsNote->setWordWrap(true); DetailsLayout->addWidget(DetailsNote); LabRows->addWidget(DetailsCard);
    auto* SecurityCard = new fm::ui::Card(Laboratory);
    auto* SecurityLayout = new QVBoxLayout(SecurityCard);
    SecurityLayout->addWidget(new QLabel(tr("보안"), SecurityCard));
    auto* VerifyPackages = new QCheckBox(tr("패키지 검증"), SecurityCard);
    VerifyPackages->setObjectName("hc.settings.verifyPackagesOnOpen");
    SecurityLayout->addWidget(VerifyPackages);
    auto* VerifyNote = new QLabel(tr("켜면 F3·F4·Ctrl+Q에서 사용하는 뷰어·편집기 패키지를 열 때마다 검증합니다. 기본값인 꺼짐은 시작 시 백그라운드에서 검증하고, 파일 잠금이 유지되는 동안 결과를 재사용합니다."), SecurityCard);
    VerifyNote->setWordWrap(true);
    SecurityLayout->addWidget(VerifyNote);
    connect(VerifyPackages, &QCheckBox::toggled, this, [this] { ui.btnApply->setEnabled(true); });
    LabRows->addWidget(SecurityCard);
    LabRows->addStretch();
    keyboardSettings_ = new hc::ui::KeyboardSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(keyboardSettings_);
    // Resolve page indices from widgets so removing a page cannot retarget navigation.
    menuSettings_ = new hc::ui::MenuBarSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(menuSettings_);
    books_ = new hc::books::BookOptions(ui.stkOpts);
    ui.stkOpts->addWidget(books_->Page());
    connect(books_->Page(), &hc::books::ui::SettingsPage::edited, this, [this] { ui.btnApply->setEnabled(true); });
    connect(ui.stkOpts, &QStackedWidget::currentChanged, this, [this](int Index) {
        const bool ShowBooks = ui.stkOpts->widget(Index) == books_->Page();
        // 서적은 스크롤 영역 안에 이미 32 · 24 여백이 있다.
        if (auto* Area = findChild<QWidget*>("hc.settings.pageArea"))
            Area->layout()->setContentsMargins(ShowBooks ? QMargins{} : QMargins(23, 15, 23, 15));
        if (ShowBooks) books_->Open(hc::books::BookService::Instance());
    });
    gitSettings_ = hc::git::ui::MakeSettingsPage(ui.stkOpts);
    ui.stkOpts->addWidget(gitSettings_);
    connect(gitSettings_, &hc::git::ui::SettingsPage::edited, this, [this] { ui.btnApply->setEnabled(true); });
    connect(gitSettings_, &hc::git::ui::SettingsPage::saveReady, this, [this](bool Close) {
        if (SaveSettings() && Close) accept();
    });
    connect(this, &QDialog::finished, gitSettings_, &hc::git::ui::SettingsPage::CancelPending);
    audioSettings_ = new hc::ui::AudioSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(audioSettings_);
    audioSettings_->SetChanged([this] { ui.btnApply->setEnabled(true); });
    auto* VideoScroll = new QScrollArea(ui.stkOpts);
    VideoScroll->setWidgetResizable(true);
    VideoScroll->setFrameShape(QFrame::NoFrame);
    videoSettings_ = new hc::video::VideoSettingsPage(VideoScroll);
    videoSettings_->SetChanged([this] { ui.btnApply->setEnabled(true); });
    VideoScroll->setWidget(videoSettings_);
    ui.stkOpts->addWidget(VideoScroll);
    processServiceSettings_ = new hc::ui::ProcessServiceSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(processServiceSettings_);
    processServiceSettings_->SetChanged([this] { ui.btnApply->setEnabled(true); });
    auto* IndexPage = new QWidget(ui.stkOpts);
    IndexPage->setObjectName("hc.settings.fileIndex");
    ui.stkOpts->addWidget(IndexPage);
    auto* IndexLayout = new QVBoxLayout(IndexPage);
    auto* IndexHeader = new fm::ui::DialogHeader(IndexPage);
    IndexHeader->setTitle(tr("파일 색인"));
    IndexHeader->setSubtitle(tr("HC 자체 색인기(hc-indexd)의 상태, 색인 범위, 검색 방식을 설정합니다. 색인기 설정은 설치 폴더의 HyperIndexer.json에 저장됩니다."));
    IndexHeader->setSubtitleWrap(true);
    IndexLayout->addWidget(IndexHeader);
    auto* IndexTabs = new QTabWidget(IndexPage);
    IndexLayout->addWidget(IndexTabs);
    IndexTabs->setObjectName("hc.settings.fileIndex.tabs");
    indexOptions_ = new hc::index::IndexOptions(IndexTabs, [this] { ui.btnApply->setEnabled(true); });
    auto* IndexStartup = IndexPage->findChild<QComboBox*>("hc.settings.fileIndex.startup");
    indexOptions_->BindShared(findChild<QCheckBox*>("hc.settings.folderSizeUseEverything"),
        findChild<QCheckBox*>("hc.navigation.quickFind.everythingKorean"),
        findChild<QSpinBox*>("hc.navigation.quickFind.everythingDisplayIntervalMs"));
    connect(IndexStartup, &QComboBox::activated, this, [this, IndexStartup] {
        IndexStartup->setProperty("hc.acceptWritableInstallRisk", false);
        const auto Chosen = static_cast<hc::index::StartupMode>(IndexStartup->currentData().toInt());
        if (Chosen == hc::index::StartupMode::Service && hc::index::UserStartupMode() != hc::index::StartupMode::Service) {
            // 일반 사용자가 쓸 수 있는 설치는 SYSTEM 권한 상승 위험을 확인받는다. 취소하면 이전 실행 방식으로 되돌린다.
            const auto Choice = hc::index::IndexOptions::ConfirmServiceMode(this);
            if (Choice == hc::index::ServiceInstallChoice::Cancelled || Choice == hc::index::ServiceInstallChoice::Refused) {
                IndexStartup->setCurrentIndex(IndexStartup->findData(int(hc::index::UserStartupMode())));
                return;
            }
            IndexStartup->setProperty("hc.acceptWritableInstallRisk", Choice == hc::index::ServiceInstallChoice::Accepted);
        }
        ui.btnApply->setEnabled(true);
    });
    connect(ui.stkOpts, &QStackedWidget::currentChanged, IndexPage, [this, IndexPage](int Page) {
        if (ui.stkOpts->widget(Page) != IndexPage) return;
        indexOptions_->Refresh();
    });
    auto* WorkspacePage = new QWidget(ui.stkOpts);
    WorkspacePage->setObjectName("hc.settings.workspaces");
    ui.stkOpts->addWidget(WorkspacePage);
    auto* WorkspaceLayout = new QVBoxLayout(WorkspacePage);
    auto* WorkspaceHeader = new fm::ui::DialogHeader(WorkspacePage);
    WorkspaceHeader->setTitle(tr("워크스페이스"));
    WorkspaceHeader->setSubtitle(hc::ui::workspace::CWorkspaceSettingsPage::Description());
    WorkspaceHeader->setSubtitleWrap(true);
    WorkspaceLayout->addWidget(WorkspaceHeader);
    auto* WorkspaceScroll = new QScrollArea(WorkspacePage);
    WorkspaceScroll->setWidgetResizable(true);
    WorkspaceScroll->setFrameShape(QFrame::NoFrame);
    workspaceSettings_ = new hc::ui::workspace::CWorkspaceSettingsPage(WorkspaceScroll);
    WorkspaceScroll->setWidget(workspaceSettings_);
    WorkspaceLayout->addWidget(WorkspaceScroll, 1);
    connect(workspaceSettings_, &hc::ui::workspace::CWorkspaceSettingsPage::edited, this, [this] { ui.btnApply->setEnabled(true); });
    workspaceSettings_->SetLossQuestion([this](const QString& Workspace, const QStringList& Panels, const QString& Title) {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        const auto* App = CAppWindows::Existing();
        const auto* Shown = App && Panels.isEmpty() ? App->Showing(Workspace) : nullptr;
        const bool Confirm = Shown && (Shown != parentWidget() || !App->CanDetach(Workspace, Shown));
        return Bridge && Bridge->Workspaces() ? Bridge->Workspaces()->AskLoss(Workspace, Panels, Title, this, Confirm) : std::optional(hc::ui::UnsavedItems{});
    });
    workspaceSettings_->SetCloseQuestion([this](const QString& Workspace, const QString& Panel, int Tabs, const QString& Into) {
        using Answer = hc::ui::workspace::CWorkspaceSettingsPage::CloseAnswer;
        hc::ui::workspace::CPanelCloseDialog Dialog(Workspace, Panel, Tabs, Into, this);
        return Dialog.exec() != QDialog::Accepted ? Answer::Cancel : Dialog.MoveTabs() ? Answer::Move : Answer::Close;
    });
    static_assert(hc::ui::workspace::CWorkspaceSettingsPage::MaxTabs == CmpPanel::MaxTabs);
    workspaceSettings_->SetNotice([this](const QString& Text) { hc::ui::MessageDialog::information(this, tr("워크스페이스"), Text); });
    connect(workspaceSettings_, &hc::ui::workspace::CWorkspaceSettingsPage::draftsClearRequested, this, [this] {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge || !Bridge->Workspaces()) return;
        if (hc::ui::MessageDialog::question(this, tr("고치던 값 지우기"), tr("보관한 값을 모두 지울까요? 지금 화면에서 고치는 값은 그대로 둡니다."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        Bridge->Workspaces()->ClearDrafts();
        workspaceSettings_->SetDraftCount(0);
    });
    connect(workspaceSettings_, &hc::ui::workspace::CWorkspaceSettingsPage::workspacesApplied, this, [this](const QList<hc::ui::workspace::WorkspaceSetup>& Items, const hc::ui::UnsavedItems& Approved) {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge || !Bridge->Workspaces()) return;
        Bridge->Workspaces()->ApplySetups(Items, Approved);
        // 새로 받은 id 와 바꾸지 못한 것까지 실제 상태로 다시 보인다.
        workspaceSettings_->SetCreateOptions(Bridge->Workspaces()->Options());
        workspaceSettings_->SetWorkspaces(Bridge->Workspaces()->Setups());
    });
    auto* Permissions=hc::ui::PermissionSettingsPage(ui.stkOpts); ui.stkOpts->addWidget(Permissions);
    connections_ = new hc::remote::ui::Connections(hc::settings::Paths().directory_, ui.stkOpts);
    ui.stkOpts->addWidget(connections_);
    auto* AcceptPage = new hc::remote::peer::ui::Accept(hc::remote::peer::Current(), ui.stkOpts);
    ui.stkOpts->addWidget(AcceptPage);
    connect(AcceptPage, &hc::remote::peer::ui::Accept::Changed, this, [this] { ui.btnApply->setEnabled(true); });
    connect(connections_, &hc::remote::ui::Connections::Changed, this, [this] { ui.btnApply->setEnabled(true); });
    passwordSettings_ = new hc::passwords::SettingsPage(ui.stkOpts); ui.stkOpts->addWidget(passwordSettings_);
    connect(passwordSettings_, &hc::passwords::SettingsPage::Changed, this, [this] { ui.btnApply->setEnabled(true); });
    const QSignalBlocker Block(ui.lstOptCate); ui.lstOptCate->clear();
    using D = fm::ui::SettingsDelegate;
    const QList<QPair<QString, QWidget*>> Pages{
        {tr("일반"), nullptr},
        {tr("일반 · 모양"), General}, {tr("키보드"), keyboardSettings_}, {tr("메뉴바"), menuSettings_},
        {tr("모양"), nullptr},
        {tr("테마 색상"), themeSettings_}, {tr("글꼴"), fontSettings_}, {tr("파일 그룹 · 색상"), FileColorsScroll},
        {tr("파일 패널"), nullptr},
        {tr("워크스페이스"), WorkspacePage}, {tr("파일 패널"), ui.pgDisplay}, {tr("열 · 사용자 정의 열"), ui.pgCustomColumns}, {tr("썸네일 보기"), Thumbnails},
        {tr("파일 작업 · 찾기"), nullptr},
        {tr("파일 작업"), Jobs}, {tr("탐색"), findChild<QWidget*>("hc.settings.navigation")}, {tr("파일 색인"), IndexPage},
        {tr("도구"), nullptr}, {tr("서적"), books_->Page()}, {tr("Git"), gitSettings_}, {tr("연결 관리"), connections_}, {tr("접속 허용"), AcceptPage}, {tr("태그 관리"), TagPage},
        {tr("오디오 도구"), audioSettings_}, {tr("동영상"), VideoScroll}, {tr("프로세스 · 서비스"), processServiceSettings_},
        {tr("보안"), nullptr},
        {tr("관리자 권한"), Permissions}, {tr("비밀번호 관리"), passwordSettings_},
        {tr("확장 · 고급"), nullptr},
        {tr("플러그인 관리"), ui.pgPluginManage}, {tr("실험실"), Laboratory}
    };
    ui.lstOptCate->setItemDelegate(new D(D::Navigation, ui.lstOptCate));
    for (const auto& [Name, Widget] : Pages) {
        auto* Item = new QListWidgetItem(Name, ui.lstOptCate);
        if (Widget) {
            const int Page = ui.stkOpts->indexOf(Widget);
            Item->setData(Qt::UserRole, Page);
            // The page for tags got the page for comics later: "new" the first time, "changed" for those who know it.
            const bool KnownTags = committedSettings_["general"].toObject()["settingsPageNotices"].toArray().contains("tags-1");
            const QString Key = Widget == AcceptPage ? "peer-1" : Widget == connections_ ? "connections-1" : Widget == VideoScroll ? "video-1" : Widget == WorkspacePage ? "workspaces-1"
                : Widget == TagPage ? (KnownTags ? "tags-2" : "tags-1") : Widget == Laboratory ? "lab-tags-1"
                : Widget == ui.pgCustomColumns ? "columns-tags-1" : "";
            if (!Key.isEmpty() && !committedSettings_["general"].toObject()["settingsPageNotices"].toArray().contains(Key)) {
                const auto Badge = (Key == "peer-1" || Key == "tags-1" || Key == "connections-1" || Key == "video-1" || Key == "workspaces-1") ? tr("새") : tr("바뀜");
                Item->setData(hc::ui::SettingsSearch::NoticeRole, Badge);
                Item->setData(D::Count, Badge);
                connect(ui.stkOpts, &QStackedWidget::currentChanged, this, [this, Item, Page, Key](int Index) {
                    if (Index != Page || !Item->data(hc::ui::SettingsSearch::NoticeRole).isValid()) return;
                    visitedPages_.append(Key); if (Key == "tags-1") visitedPages_.append("tags-2");
                    Item->setData(hc::ui::SettingsSearch::NoticeRole, {});
                    Item->setData(D::Count, {});
                });
            }
        }
        else { Item->setData(D::Heading, true); Item->setFlags(Qt::NoItemFlags); }
    }
    // One footer row: state dot + status at the left, OK · Cancel · Apply at the right; the file path is a tooltip.
    auto* SaveStatus = new SettingsStatusLabel(ui.frmFooter); SaveStatus->setObjectName("hc.settings.saveStatus"); SaveStatus->setTextFormat(Qt::PlainText);
    SaveStatus->setText(tr("초안 · 적용/확인으로 저장 · 취소로 이전 설정 유지")); SaveStatus->setToolTip(hc::settings::AppSettings().FileName());
    if (auto* Spacer = ui.horizontalLayout->itemAt(0); Spacer && Spacer->spacerItem()) delete ui.horizontalLayout->takeAt(0);
    // 종이색은 Carbon 시안 설정 창(hc-50-settings-*): 바닥 줄 64(.df — 단추 32 + 위아래 15 + 틀 1), 상태 글자 12/16 보조색,
    // 탐색 열 256(.nav) · 찾기 칸 여백 16 · 8, 페이지 여백 위아래 24 · 좌우 32. 다른 디자인은 예전 값.
    const bool Paper = fm::style::themeColorsFor(this).isPaperFluent();
    ui.horizontalLayout->insertWidget(0, SaveStatus, 1); ui.horizontalLayout->setContentsMargins(Paper ? QMargins(15, 15, 15, 15) : QMargins(16, 8, 16, 8)); ui.horizontalLayout->setSpacing(8);
    if (Paper) {
        const auto StatusTone = [SaveStatus] {
            SaveStatus->setFont(fm::style::pixelFont(QApplication::font(), 12));
            auto Palette = SaveStatus->palette(); Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(SaveStatus)[fm::style::Token::Fg2]); SaveStatus->setPalette(Palette);
        };
        StatusTone();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, SaveStatus, StatusTone);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, SaveStatus, StatusTone);
        // 바닥 단추 순서는 시안 .df 의 취소 · 적용 · 확인(주 단추 오른쪽 끝). 확인 · 취소 · 적용 단축키와 Enter/Esc 는 단추에 걸려
        // 순서와 상관없다. Tab 순서는 보이는 순서(취소 → 적용 → 확인)를 따른다.
        for (auto* Button : {ui.btnCancel, ui.btnApply, ui.btnOK}) { ui.horizontalLayout->removeWidget(Button); ui.horizontalLayout->addWidget(Button); }
        setTabOrder(ui.btnCancel, ui.btnApply); setTabOrder(ui.btnApply, ui.btnOK);
        const auto SizeButtons = [this] {
            const auto Fit = [](QPushButton* Button, int Width) {
                const int Label = Button->fontMetrics().size(Qt::TextShowMnemonic, Button->text()).width();
                Button->setFixedWidth(qMax(Width, Label + 24));
            };
            Fit(ui.btnCancel, 82); Fit(ui.btnApply, 83); Fit(ui.btnOK, 85);
        };
        SizeButtons();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, SizeButtons);
    }
    ui.frmFooter->setFrameShape(QFrame::StyledPanel); fm::style::setFooter(ui.frmFooter);
    fm::style::setButtonRole(ui.btnOK, fm::style::ButtonRole::Primary);
    ui.lstOptCate->setProperty(fm::style::props::kSoftSelection, true); ui.lstOptCate->setFrameShape(QFrame::NoFrame);
    auto* Sidebar = new SettingsSidebar(this); auto* SidebarLayout = new QVBoxLayout(Sidebar); SidebarLayout->setContentsMargins(0, 0, 0, 0);
    Sidebar->setObjectName("hc.settings.sidebar");
    Sidebar->setFixedWidth(Paper ? 256 : qBound(210, ui.lstOptCate->sizeHintForColumn(0), 260));
    if (Paper) {
        // 탐색 열이 창 왼쪽 끝 · 바닥 단추 줄까지 닿고, 페이지는 위아래 24 · 좌우 32 안쪽에서 시작한다
        // (페이지 레이아웃의 기본 여백 9 에 스택 여백 15 · 23 을 더한다).
        // 스택(QFrame)은 틀 두께로 내용 여백을 다시 쓰므로 여백은 감싸는 칸에 둔다.
        // 공통 활성 창 테두리는 맨 위에 그려진다. 그 두께로 내용까지 밀지 않는다.
        setContentsMargins(0, 0, 0, 0);
        ui.verticalLayout->setSpacing(0);
        ui.horizontalLayout_2->setContentsMargins(0, 0, 0, 0); ui.horizontalLayout_2->setSpacing(0);
        // 동영상 쪽도 바깥쪽 23 · 15를 포함해 여백 32 · 24를 맞춘다.
        // 머리와 두 열 사이는 레이아웃에서 확보해 별도의 간격 항목이 끼어들지 않게 한다.
        videoSettings_->layout()->setContentsMargins(9, 9, 9, 9);
        videoSettings_->layout()->setSpacing(24);
        auto* PageArea = new QWidget(ui.frmContent); PageArea->setObjectName("hc.settings.pageArea");
        auto* PageAreaLayout = new QVBoxLayout(PageArea); PageAreaLayout->setContentsMargins(23, 15, 23, 15); PageAreaLayout->setSpacing(0);
        delete ui.horizontalLayout_2->replaceWidget(ui.stkOpts, PageArea);
        PageAreaLayout->addWidget(ui.stkOpts);
        SidebarLayout->setSpacing(0);
    }
    ui.lstOptCate->setMinimumWidth(0); ui.lstOptCate->setMaximumWidth(QWIDGETSIZE_MAX);
    ui.lstOptCate->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // Constrain the entire navigation column, including its search field.
    // Constraining only the list lets its parent consume unused horizontal space.
    delete ui.horizontalLayout_2->replaceWidget(ui.lstOptCate, Sidebar);
    ui.horizontalLayout_2->setStretch(0, 0); ui.horizontalLayout_2->setStretch(1, 1);
    auto* Search = Paper ? new fm::ui::SearchField(Sidebar) : new QLineEdit(Sidebar);
    Search->setObjectName("hc.settings.search"); Search->setClearButtonEnabled(true);
    Search->setPlaceholderText(Paper ? tr("설정 찾기") : tr("설정 찾기 · Ctrl+F")); Search->setAccessibleName(tr("설정 찾기"));
    if (Paper) {
        auto* Hint = new QLabel(tr("Ctrl+F"), Search);
        Hint->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* HintLayout = new QHBoxLayout(Search);
        HintLayout->setContentsMargins(0, 0, 16, 0);
        HintLayout->addWidget(Hint, 0, Qt::AlignRight | Qt::AlignVCenter);
        connect(Search, &QLineEdit::textChanged, Hint, [Hint](const QString& Text) { Hint->setVisible(Text.isEmpty()); });
        StyleSettingsHelp(Hint);
        Search->setFont(QApplication::font());
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Search,
            [Search] { Search->setFont(QApplication::font()); });
        auto* SearchRow = new QHBoxLayout; SearchRow->setContentsMargins(16, 16, 16, 8); SearchRow->addWidget(Search);
        SidebarLayout->addLayout(SearchRow);
    } else SidebarLayout->addWidget(Search);
    SidebarLayout->addWidget(ui.lstOptCate, 1);
    auto* Find = new QShortcut(hc::defaults::SettingsFindShortcut<QKeySequence>(), this); connect(Find, &QShortcut::activated, Search, qOverload<>(&QWidget::setFocus));
    const auto ToggleTags = [this, TagLink, TagHint, EnableLink](bool Enabled) {
        TagHint->setEnabled(Enabled);
        TagLink->setEnabled(Enabled);
        EnableLink->parentWidget()->setVisible(!Enabled);
        ui.btnApply->setEnabled(true);
    };
    ToggleTags(false);
    connect(EnableTags, &QCheckBox::toggled, this, ToggleTags);
    auto* Count = new QLabel(Sidebar); Count->setObjectName("hc.settings.matchCount");
    if (Paper) Count->setContentsMargins(16, 4, 16, 8);
    SidebarLayout->addWidget(Count);
    search_ = new hc::ui::SettingsSearch(ui.stkOpts, ui.lstOptCate, Search, Count);
    if (Paper) for (int Page = 0; Page < ui.stkOpts->count(); ++Page) {
        if (ui.stkOpts->widget(Page) == books_->Page()) continue;
        StyleSettingsHelpLabels(ui.stkOpts->widget(Page));
        SpaceSettingsHeader(ui.stkOpts->widget(Page));
    }
    search_->SelectPage(General);
    connect(EnableLink, &QLabel::linkActivated, this, [this, EnableTags] { search_->Reveal(EnableTags); });
    connect(CompanionLink, &QLabel::linkActivated, this, [this, CompanionCard] {
        search_->Reveal(CompanionCard->findChild<QCheckBox*>("hc.settings.companions.copy"));
    });
    connect(TagLink, &QPushButton::clicked, this, [this, Capacity] { search_->Reveal(Capacity); });
}
