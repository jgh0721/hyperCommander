#include "stdafx.h"
#include "documentThemeAdapter.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include <QApplication>
#include <QDialog>
#include <QPlainTextEdit>
#include <QWidget>
#include <QFontDatabase>
#include <QChildEvent>
#include <QStyle>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include "UniqueLibs/productFont.hpp"
#include <QMenu>
#include <QMenuBar>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productTheme.hpp"
namespace hc::document
{
    namespace
    {
        // A viewer can live on the SDK GUI thread. Keep its style local rather
        // than changing QApplication's style from that thread. QWidget styles
        // do not inherit, so include children created by later document loads.
        class LocalTheme final : public QObject
        {
        public:
            explicit LocalTheme(QWidget& Root) : QObject(&Root), root_(Root),
                style_(fm::style::createStyle(hc::theme::ProductDesign))
            {
                setObjectName("documentLocalTheme");
                style_->setParent(this);
                watch(&Root);
                Root.setPalette(fm::style::ThemeManager::instance().colors().toPalette());
                connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed,
                    this, [this] { root_.setPalette(fm::style::ThemeManager::instance().colors().toPalette()); root_.update(); });
            }
            void ApplyFonts(const QFont& Menu, bool Viewer)
            {
                viewer_ = Viewer;
                menuFont_ = Menu;
                for (auto* Widget : root_.findChildren<QWidget*>()) applyFont(Widget);
            }
            const QFont& MenuFont() const { return menuFont_; }
            bool Viewer() const { return viewer_; }
            void Detach()
            {
                // QWidgetAction reparents controls while toolbars are destroyed.
                // Drop their borrowed style before deleting its owner, while
                // the workspace and every control still have QWidget vtables.
                root_.removeEventFilter(this);
                for (auto* Child : root_.findChildren<QObject*>()) Child->removeEventFilter(this);
                const auto Widgets = root_.findChildren<QWidget*>();
                for (auto* Widget : Widgets) Widget->setStyle(nullptr);
                root_.setStyle(nullptr);
            }
        protected:
            bool eventFilter(QObject* Object, QEvent* Event) override
            {
                if (Event->type() == QEvent::ChildAdded || Event->type() == QEvent::ChildPolished)
                    watch(static_cast<QChildEvent*>(Event)->child());
                // 문서를 연 후 만드는 메뉴도 호스트 루트 안에서만 갱신한다.
                if (Event->type() == QEvent::Polish)
                    if (auto* Widget = qobject_cast<QWidget*>(Object)) applyFont(Widget);
                if (Event->type() == QEvent::Polish)
                    if (auto* Widget = qobject_cast<QWidget*>(Object); Widget && Widget->style() != style_ && !ownsMenuStyle(Widget))
                        Widget->setStyle(style_);
                return false;
            }
        private:
            // 자막·오디오 메뉴는 행 높이와 마우스 영역을 맞추는 전용 스타일을 직접 소유한다.
            static bool ownsMenuStyle(QWidget* Widget)
            {
                return qobject_cast<QMenu*>(Widget) && Widget->style()->parent() == Widget;
            }
            void applyFont(QWidget* Widget)
            {
                if (ownsMenuStyle(Widget)) return;
                if (qobject_cast<QMenu*>(Widget) || qobject_cast<QMenuBar*>(Widget))
                    Widget->setFont(menuFont_);
                else if (Widget->objectName() == "documentStatusBar")
                    Widget->setFont(viewer_ ? QFont() : fm::style::pixelFont(root_.font(), 12));
            }
            void watch(QObject* Object)
            {
                if (Object == this || Object == style_) return;
                Object->installEventFilter(this);
                if (auto* Widget = qobject_cast<QWidget*>(Object); Widget && Widget->style() != style_ && !ownsMenuStyle(Widget))
                    Widget->setStyle(style_);
                const auto Children = Object->children();
                for (auto* Child : Children) watch(Child);
            }
            bool viewer_ = false;
            QFont menuFont_;
            QWidget& root_;
            QStyle* style_;
        };
    }
    namespace
    {
        QString& RequestedMode() { static QString Mode = hc::defaults::edit::WorkspaceValue("themeMode").toString(); return Mode; }
        QString& ProductMode() { static QString Mode = hc::defaults::edit::ProductThemeFallback; return Mode; }
        QJsonObject& AppliedProduct() { static QJsonObject Value; return Value; }
        void ApplyScheme(const QString& Mode)
        {
            fm::style::ThemeManager::instance().setScheme(Mode == "light" ? fm::style::ThemeManager::Scheme::Light : Mode == "dark"
                ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::System);
        }
        QJsonObject ReadRoot(const QString& Path)
        {
            QFile File(Path); if (!File.open(QIODevice::ReadOnly)) return {};
            return QJsonDocument::fromJson(File.readAll()).object();
        }
    }
    QStringList DocumentThemeAdapter::ProductThemeFiles(const QString& Directory)
    {
        return {hc::defaults::SettingsFile(Directory), hc::defaults::edit::SettingsFile(Directory)};
    }
    QJsonObject DocumentThemeAdapter::ReadProductTheme(const QString& Directory)
    {
        const auto Files = ProductThemeFiles(Directory);
        auto Root = ReadRoot(Files[0]);
        if (Root.isEmpty()) Root = ReadRoot(Files[1]);
        if (Root.isEmpty()) return {};
        // 동영상 키도 같은 파일 변경 알림으로 이미 열린 창에 전달한다.
        return {{"appearance", Root["appearance"]}, {"general", Root["general"]},
            {"shortcuts", QJsonObject{{"videoView", Root["shortcuts"].toObject()["videoView"]}}}};
    }
    bool DocumentThemeAdapter::LoadProductTheme(const QString& Directory)
    {
        return ApplyProductTheme(ReadProductTheme(Directory));
    }
    bool DocumentThemeAdapter::ApplyProductTheme(const QJsonObject& Root, QWidget* HostedRoot)
    {
        if (Root.isEmpty()) return false;
        const auto Appearance = Root["appearance"].toObject(); const auto General = Root["general"].toObject();
        // 색 캐시는 프로세스 전체에 공유되지만 각 호스트 창에는 처음부터 글꼴을 걸어야 한다.
        if (HostedRoot) {
            const auto Fonts = Appearance["fonts"].toObject();
            const hc::theme::AreaFonts Roles(Fonts);
            if (!Roles.viewer_) hc::fonts::RegisterBundledFonts(Roles.chrome_.family());
            hc::fonts::RegisterBundledFonts(Roles.menu_.family());
            // 열린 호스트에서 기본값으로 전환할 때도 이전에 지정한 글꼴과 비율을 해제한다.
            HostedRoot->setFont(Roles.viewer_ ? QFont() : Roles.chrome_);
            fm::style::ThemeManager::instance().setUiFontPx(Roles.viewer_ ? 15 : hc::theme::DisplayFontPx(Roles.chrome_));
            if (auto* Local = HostedRoot->findChild<QObject*>("documentLocalTheme", Qt::FindDirectChildrenOnly))
                static_cast<LocalTheme*>(Local)->ApplyFonts(Roles.menu_, Roles.viewer_);
        }
        const QJsonObject Product{{"scheme", Appearance["watercolorTheme"]}, {"mode", General["themeMode"]}, {"mono", General["monoFontFamily"]},
            {"monoPx", General["monoFontPx"]}, {"darkTitle", General["darkTitleBar"]}};
        if (Product == AppliedProduct()) return true;
        AppliedProduct() = Product;
        const auto Mode = General["themeMode"].toString(hc::defaults::DefaultValue("general/themeMode").toString());
        ProductMode() = Mode == "light" || Mode == "dark" ? Mode : QString(hc::defaults::edit::ProductThemeFallback);
        auto& Theme = fm::style::ThemeManager::instance();
        fm::style::ThemeManager::Batch Batch(Theme);
        Theme.setColorScheme(hc::theme::ReadProductScheme(Appearance["watercolorTheme"].toObject()));
        hc::fonts::RegisterBundledFonts(General["monoFontFamily"].toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()));
        Theme.setMonoFont(General["monoFontFamily"].toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()), General["monoFontPx"].toInt(hc::defaults::DefaultValue("general/monoFontPx").toInt()));
        Theme.setDarkTitleBar(General["darkTitleBar"].toBool(hc::defaults::DefaultValue("general/darkTitleBar").toBool()));
        if (RequestedMode() == "product") ApplyScheme(ProductMode());
        return true;
    }
    void DocumentThemeAdapter::Install(QApplication& App)
    {
        auto& Theme = fm::style::ThemeManager::instance();
        if (!Theme.isInstalled()) {
            Theme.setDesign(hc::theme::ProductDesign); Theme.install(App);
            // Use the platform's installed UI family before WindowChrome asks for
            // font metrics. Optional theme font names trigger a full alias scan
            // on first layout when those families are absent on this machine.
            auto Font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
            Font.setPixelSize(13);
            App.setFont(Font);
        }
    }
    void DocumentThemeAdapter::InstallLocal(QWidget& Widget)
    {
        fm::style::ThemeManager::instance().setDesign(hc::theme::ProductDesign);
        new LocalTheme(Widget);
    }
    void DocumentThemeAdapter::InstallLocalWindow(QDialog& Window, const QWidget& Host)
    {
        // 호스트 앱의 스타일은 Windows 기본이다. 작업 공간 밖에서 부모 없이 뜨는 창은 지역 테마를 받지 못해 탭 · 단추 ·
        // 목록이 HC 와 다른 크기와 모양으로 그려졌다(설정 탭 높이 32 대신 약 23). 글꼴을 먼저 옮겨 크기 계산도 같게 한다.
        Window.setFont(Host.font());
        InstallLocal(Window);
        const auto* Source = Host.findChild<QObject*>("documentLocalTheme", Qt::FindDirectChildrenOnly);
        auto* Target = Window.findChild<QObject*>("documentLocalTheme", Qt::FindDirectChildrenOnly);
        if (Source && Target)
            static_cast<LocalTheme*>(Target)->ApplyFonts(static_cast<const LocalTheme*>(Source)->MenuFont(), static_cast<const LocalTheme*>(Source)->Viewer());
        // 빌려 준 스타일은 창이 지워지기 전에 거둔다(ReleaseLocal 과 같은 이유).
        QObject::connect(&Window, &QDialog::finished, &Window, [&Window] { ReleaseLocal(Window); });
    }
    void DocumentThemeAdapter::ReleaseLocal(QWidget& Widget)
    {
        auto* Theme = Widget.findChild<QObject*>("documentLocalTheme", Qt::FindDirectChildrenOnly);
        if (!Theme) return;
        static_cast<LocalTheme*>(Theme)->Detach();
        delete Theme;
    }
    bool DocumentThemeAdapter::SetMode(const QString& Mode)
    {
        if (Mode != "product" && Mode != "system" && Mode != "light" && Mode != "dark") return false;
        RequestedMode() = Mode; ApplyScheme(Mode == "product" ? ProductMode() : Mode); return true;
    }
    void DocumentThemeAdapter::Attach(QPlainTextEdit* Editor)
    {
        auto& Theme = fm::style::ThemeManager::instance();
        auto Apply = [Editor] {
            const auto& Current = fm::style::ThemeManager::instance();
            auto Font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            if (!Current.monoFontFamily().isEmpty()) { hc::fonts::RegisterBundledFonts(Current.monoFontFamily()); Font.setFamily(Current.monoFontFamily()); }
            Font.setPixelSize(Current.monoFontPx()); Editor->setFont(Font);
            Editor->setPalette(QApplication::palette());
        };
        QObject::connect(&Theme, &fm::style::ThemeManager::changed, Editor, Apply);
        QObject::connect(&Theme, &fm::style::ThemeManager::fontsChanged, Editor, Apply);
        Apply();
    }
}
