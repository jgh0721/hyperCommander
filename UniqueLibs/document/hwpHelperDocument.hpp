#pragma once
#include "hwpBundleHost.hpp"
#include "hwpInputTransfer.hpp"
#include "hwpEditBridge.hpp"
#include "hwpPrintBridge.hpp"
#include <QObject>
#include <QWindow>
#include <QJsonObject>
#include <cstdint>
#include <memory>
#include <vector>
namespace hc::document
{
    // GUI-thread native pipe controller; never exposed to WebChannel.
    // Bundle must already be approved by the caller. A null bundle denies all work.
    class HwpHelperDocument final : public QObject
    {
    public:
        explicit HwpHelperDocument(std::shared_ptr<const HwpBundle> Bundle,
            std::uintptr_t ParentWindow = 0, int LoadTimeoutMs = 30000, bool AllowEdit = false);
        ~HwpHelperDocument() override;
        QJsonObject Handle(const QJsonObject& Request);
        void Refresh();
        // Loads the read-only page of one engine before a document is admitted. The page waits without
        // any document data; DocumentStart hands it the input, or creates another page when it does not fit.
        void Prepare(bool Office);
        bool RendererCreated() const { return bool(view_); }
        qint64 RendererPid() const;
        bool Started() const { return state_ != "idle"; }
        bool Editing() const { return editing_; }
        bool Failed() const { return state_ == "failed"; }
    protected:
        bool eventFilter(QObject* Object,QEvent* Event) override;
    private:
        bool office_ = false;
        bool navigate(const QString& Key);
        QJsonObject status() const;
        void fail(const QString& Code);
        bool createView(bool Office, QString& Error);
        bool attachView(QString& Error);
        void discardView();
        std::shared_ptr<const HwpBundle> bundle_;
        HwpInputTransfer input_;
        HwpEditBridge editor_;
        HwpPrintBridge print_;
        bool allowEdit_ = false, editing_ = false;
        QJsonObject identity_;
        QByteArray inputSha_;
        std::unique_ptr<QWindow> parentWindow_;
        std::unique_ptr<HwpBundleView> view_;
        bool viewOffice_ = false;
        unsigned viewDpi_ = 0;
        std::uintptr_t parent_, child_ = 0;
        int timeoutMs_;
        QString state_ = "idle", error_;
    };

    // The one document of a helper process, replaceable by an empty one. Recycling destroys all that a
    // read-only document left (page, profile, renderer process, bridges and input bytes) and keeps only
    // the started browser and the verified package files for the next document of the same owner.
    class HwpHelperSession final : public QObject
    {
        Q_OBJECT
    public:
        explicit HwpHelperSession(std::shared_ptr<const HwpBundle> Bundle,
            std::uintptr_t ParentWindow = 0, int LoadTimeoutMs = 30000, bool AllowEdit = false);
        ~HwpHelperSession() override;
        // "hwp", "office", "hwp-edit" or "office-edit". An editor page needs the grant of its document,
        // so only its files are read ahead.
        static bool IsEngine(const QString& Engine);
        void Prepare(const QString& Engine);
        QJsonObject Handle(const QJsonObject& Request);
        void Refresh() { document_->Refresh(); }
        const HwpHelperDocument& Document() const { return *document_; }
        // Renderers of recycled documents that have not exited yet.
        int RetiringRenderers() const { return int(retiring_.size()); }
    signals:
        // A renderer kept a closed document alive. The owner of this process must end it.
        void RetirementFailed();
    private:
        void create();
        bool recycle(const QString& Engine);
        std::shared_ptr<const HwpBundle> bundle_;
        std::uintptr_t parent_;
        int timeoutMs_;
        bool allowEdit_;
        std::unique_ptr<HwpHelperDocument> document_;
        std::vector<std::shared_ptr<void>> retiring_;
    };
}
