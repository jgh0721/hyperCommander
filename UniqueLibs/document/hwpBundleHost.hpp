#pragma once
#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QWidget>
#include <QPointer>
#include <QWaitCondition>
#include "hwpLoadBridge.hpp"
#include <functional>
#include <memory>
#include <optional>

class QWebEngineView;
class QWebEngineProfile;
namespace hc::document
{
    // Pins come from native package approval, never a manifest inside an
    // untrusted bundle. This verifies bytes; it does not confer package trust.
    class HwpEditBridge;
    class HwpPrintBridge;
    class HwpBundle final
    {
    public:
        // Reads and verifies every file before returning.
        static std::shared_ptr<const HwpBundle> LoadPinned(const QString& Root,
            const QMap<QString, QByteArray>& Pins, QString& Error, bool Office = false);
        // Checks the pin list, the paths and the sizes only. A file is read and compared with its
        // pin before its first use, so a page that needs a few files does not wait for the rest.
        // Bytes that do not match are never returned.
        static std::shared_ptr<const HwpBundle> OpenPinned(const QString& Root,
            const QMap<QString, QByteArray>& Pins, QString& Error, bool Office = false);
        bool IsOffice() const { return office_; }
        bool Allows(const QUrl& Url) const;
        // Blocks while the file is verified for the first time; empty when it is denied.
        QByteArray Bytes(const QUrl& Url) const;
        // Verified bytes, nullopt when denied. Thread-safe; Verified blocks, Cached does not.
        std::optional<QByteArray> Verified(const QString& Name) const;
        std::optional<QByteArray> Cached(const QString& Name) const;
        // Verifies the files a first page needs on worker threads. Unknown names are ignored.
        static void Preload(const std::shared_ptr<const HwpBundle>& Bundle, const QStringList& Names);
        HwpBundle() = default;
        HwpBundle(const HwpBundle&) = delete;
        HwpBundle& operator=(const HwpBundle&) = delete;
    private:
        std::optional<QByteArray> read(const QString& Name, QString& Error) const;
        bool office_ = false;
        QString root_;
        QMap<QString, QByteArray> pins_;
        mutable QMutex mutex_;
        mutable QWaitCondition changed_;
        mutable QHash<QByteArray, QByteArray> files_; // By pin: identical files share one copy.
        mutable QSet<QByteArray> loading_;
        mutable QSet<QString> denied_;
    };
    // Register before QApplication. No profile/page/renderer is created here.
    bool RegisterHwpScheme();
    bool HwpWebArgumentsAllowed(const QStringList& Arguments);
    bool HwpWebEnvironmentAllowed();

    // Optional helper-side surface; never linked into the ordinary viewer DLL.
    // Typed read-only bridge; no file picker, downloads or editing capability.
    class HwpBundleView final : public QWidget
    {
    public:
        static std::unique_ptr<HwpBundleView> Create(std::shared_ptr<const HwpBundle> Bundle, QString& Error, HwpEditBridge* Editor = nullptr, HwpPrintBridge* Print = nullptr);
        ~HwpBundleView() override;
        QWebEngineView* View() const { return view_; }
        bool IsOffTheRecord() const;
        HwpLoadBridge* LoadBridge() const { return bridge_; }
        // Called when a file of the bundle did not match its pin; the page cannot work without it.
        void SetDeniedHandler(std::function<void()> Handler) { denied_ = std::move(Handler); }
    private:
        std::function<void()> denied_;
        explicit HwpBundleView(std::shared_ptr<const HwpBundle> Bundle, const QString& ChannelScript, HwpEditBridge* Editor, HwpPrintBridge* Print);
        QPointer<HwpLoadBridge> bridge_;
        QWebEngineProfile* profile_;
        QWebEngineView* view_;
    };
}
