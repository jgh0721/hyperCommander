#pragma once
#include "videoHost.hpp"
#include "UniqueLibs/video/ui/pipWindow.hpp"
#include "UniqueLibs/video/ui/videoSurface.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include <fmstyle/ThemeManager.h>
#include <QApplication>
#include <QScreen>
#include <QSaveFile>

namespace hc::video
{
    // Compiled by the executable, never by the transport library.
    class PipWindowHost final : public QObject
    {
      public:
        explicit PipWindowHost(const QString &Config)
            : geometryFile_(QDir(Config).filePath("video-pip.json")), themeFile_(hc::defaults::SettingsFile(Config))
        {
        }
        ~PipWindowHost() override { detach(); }

        void Update(PipContext Context)
        {
            if (!Context.session_ || Context.session_ != current_.session_)
                detach();
            if (!Context.session_)
                return;
            const auto Title = Context.request_.displayName_.isEmpty() ? QFileInfo(Context.request_.path_).fileName()
                                                                       : Context.request_.displayName_;
            if (!window_ || current_.settings_ != Context.settings_)
                installTheme();
            const bool Topmost = Context.settings_.value("pipTopmost").toBool(true);
            const bool Changed = current_.settings_.value("pipTopmost").toBool(true) != Topmost;
            current_ = std::move(Context);
            if (!window_)
            {
                window_ = new PipWindow(current_.session_, current_.ownerAlive_, Title, current_.settings_);
                connect(window_, &PipWindow::ReturnRequested, window_, [this] { current_.return_(); });
                connect(window_, &PipWindow::ViewerRequested, window_, [this] { current_.viewer_(); });
                connect(window_, &PipWindow::FileStepRequested, window_, [this](int Step) { current_.step_(Step); });
                restore();
                connect(window_, &PipWindow::GeometrySettled, this, &PipWindowHost::save);
            }
            else if (Changed)
                window_->setWindowFlag(Qt::WindowStaysOnTopHint, Topmost);
            window_->SetOwnerAlive(current_.ownerAlive_);
            window_->SetSettings(current_.settings_);
            window_->SetMedia(Title, QDir::fromNativeSeparators(current_.request_.path_).startsWith("//"));
            window_->setWindowTitle(Title);
            VideoKeys Keys;
            const auto Table = current_.settings_.value("keys").toObject();
            for (auto It = Table.begin(); It != Table.end(); ++It)
                Keys.insert(It.key(), QKeySequence::fromString(It.value().toString(), QKeySequence::PortableText));
            window_->SetKeys(Keys);
            if (!window_->isVisible())
                window_->show();
        }

      private:
        void installTheme()
        {
            using Manager = fm::style::ThemeManager;
            auto &Theme = Manager::instance();
            if (!Theme.isInstalled())
            {
                Theme.setDesign(hc::theme::ProductDesign);
                Theme.install(*qApp);
            }
            QFile File(themeFile_);
            QJsonObject Root;
            if (File.open(QIODevice::ReadOnly))
                Root = QJsonDocument::fromJson(File.readAll()).object();
            auto General = Root.value("general").toObject();
            auto Appearance = Root.value("appearance").toObject();
            auto Mode = General.value("themeMode").toString(hc::defaults::DefaultValue("general/themeMode").toString());
            const hc::theme::AreaFonts Fonts(Appearance.value("fonts").toObject());
            hc::fonts::RegisterBundledFonts(Fonts.screen_.family());
            hc::fonts::RegisterBundledFonts(Fonts.menu_.family());
            Manager::Batch Batch(Theme);
            Theme.setColorScheme(hc::theme::ReadProductScheme(Appearance.value("watercolorTheme").toObject()));
            Theme.setScheme(Mode == "system" ? Manager::Scheme::System
                            : Mode == "dark" ? Manager::Scheme::Dark
                                             : Manager::Scheme::Light);
            Theme.setDarkTitleBar(General.value("darkTitleBar").toBool(true));
            Theme.setMonoFont(
                General.value("monoFontFamily")
                    .toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()),
                General.value("monoFontPx").toInt(hc::defaults::DefaultValue("general/monoFontPx").toInt()));
            Theme.setUiFontPx(hc::theme::DisplayFontPx(Fonts.screen_));
            QApplication::setFont(Fonts.screen_);
            QApplication::setFont(Fonts.menu_, "QMenu");
            QApplication::setFont(Fonts.menu_, "QMenuBar");
            QApplication::setPalette(Theme.colors().toPalette());
        }
        void detach()
        {
            if (!window_)
                return;
            // close() would also release the transferred player's file.
            if (auto Surface = window_->findChild<VideoSurface *>())
                Surface->SetActive(false);
            window_->hide();
            delete std::exchange(window_, nullptr);
            current_ = {};
        }
        void save(QRect R, const QString &Screen)
        {
            QJsonObject Geometry{
                {"screen", Screen}, {"x", R.x()}, {"y", R.y()}, {"width", R.width()}, {"height", R.height()}};
            auto Data = QJsonDocument(Geometry).toJson(QJsonDocument::Compact);
            QSaveFile File(geometryFile_);
            if (File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size())
                File.commit();
        }
        void restore()
        {
            QFile File(geometryFile_);
            if (!File.open(QIODevice::ReadOnly) || File.size() > 4096)
                return;
            auto Saved = QJsonDocument::fromJson(File.readAll()).object();
            int X = Saved["x"].toInt(INT_MAX), Y = Saved["y"].toInt(INT_MAX);
            int Width = Saved["width"].toInt(), Height = Saved["height"].toInt();
            if (X < -1000000 || X > 1000000 || Y < -1000000 || Y > 1000000 || Width < 240 || Height < 135 ||
                Width > 65536 || Height > 65536)
                return;
            window_->RestoreGeometry({X, Y, Width, Height}, Saved["screen"].toString());
        }
        QString geometryFile_, themeFile_;
        PipWindow *window_ = nullptr;
        PipContext current_;
    };
} // namespace hc::video
