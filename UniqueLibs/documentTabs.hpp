#pragma once

#include "previewDocumentKey.hpp"
#include "qtPluginViewerSurface.hpp"
#include <QTimer>
#include <QSet>
#include <stop_token>

namespace fm::ui { class StatusBand; }

namespace hc::document
{
    class DocumentTab;

    // 작업 스레드에서 호출한다. 압축 파일과 원격 파일은 현재 패널의 공급자를 그대로 쓴다.
    using TabResolver = std::function<storage::Result<plugins::HostedViewerSession::DocumentInput>(
        const storage::Locator&, storage::OperationContext)>;

    class DocumentTabs final : public QObject
    {
        Q_OBJECT
    public:
        DocumentTabs(QtPluginViewerController* Controller, plugins::PluginViewerOptions Viewer,
            QObject* Parent = nullptr, int Limit = 8);
        DocumentTab* Find(const storage::Locator& At, const QString& SessionId = {}) const;
        // 기존 탭이면 부모를 바꾸지 않고 그대로 반환한다.
        DocumentTab* Open(storage::Locator At, QString SessionId, QWidget* Parent, TabResolver Resolve = {});
        QList<DocumentTab*> Unparkable() const;
        bool ParkAll();
        void CheckpointNow();
        bool CheckpointForShutdown();
        void ContinueParking(bool Hurry);
        void Resume();
        bool Parking() const { return parking_; }
        bool ClosingDocuments() const;
        // Window가 사라지기 전에 부른다. 닫고 있는 문서 화면을 남은 창 Next로 넘긴다.
        void ReleaseWindow(QWidget* Window, QWidget* Next);

    signals:
        void waitRequired(DocumentTab* Tab);
        void parkFinished(QList<DocumentTab*> Remaining);

    private:
        friend class DocumentTab;
        void schedule();
        void pump();
        void remove(DocumentTab* Tab);

        QPointer<QtPluginViewerController> controller_;
        plugins::PluginViewerOptions viewer_;
        QList<QPointer<DocumentTab>> tabs_;
        QTimer timer_;
        quint64 hidden_ = 0;
        int limit_;
        bool scheduled_ = false, parking_ = false, finished_ = false, asking_ = false;
    };

    // CViewT 이외의 패널 코드에 의존하지 않는 문서 한 개의 화면이다.
    class DocumentTab final : public QWidget
    {
        Q_OBJECT
    public:
        enum class State { Dormant, Opening, Open, ReadOnly, ExternalChange, SaveFailed, Disconnected, Failed, Parked, Closed };
        ~DocumentTab() override;
        const storage::Locator& Location() const { return at_; }
        QString SessionId() const { return session_; }
        State CurrentState() const { return state_; }
        QString Title() const;
        QString Header() const;
        QString StatusLeft() const;
        QString StatusRight() const;
        QString Error() const { return error_; }
        bool Dirty() const { return dirty_; }
        // 닫거나 지우기 전에 묻는 곳에서 쓴다. Dirty() 는 상태가 옮겨진 뒤에 바뀌므로 뷰어의 지금 기록까지 본다.
        bool HasChanges() const;
        // 이전 형식에 값이 없으면 실제 뷰어의 응답이 올 때까지 미확인으로 둔다.
        bool Known() const { return known_ || session_.isEmpty(); }
        void RestoreDirty(bool Value) { if (!running_) { known_ = true; dirty_ = Value; } }
        // 지금 내용. 뷰어가 열고 있으면 문서와 편집 번호, 아니면 보관한 세션이다.
        ui::UnsavedItem Content() const;
        // 뷰어에서 마지막으로 본 문서와 편집 번호. 보관하느라 뷰어에서 닫은 뒤에도 남는다.
        ui::UnsavedItem Seen() const;
        // 버려도 된다고 답한 것이 이 문서일 때만 버린다. 답한 뒤에 고쳤는지는 뷰어가 편집 번호로 가린다.
        // 아니면 CloseRefused 이고 Error 는 document-stale-revision 이다.
        bool Discard(const std::optional<ui::UnsavedItem>& Approved);
        void Retire(bool Value = true) { retired_ = Value; refused_ = false; }
        bool CloseIfClean();
        bool DiscardBookPreview();
        bool CloseRefused() const { return refused_; }
        bool Parkable() const { return parkable_; }
        bool Busy() const;
        bool Running() const { return running_; }
        bool HasInputFocus() const;
        void Focus();
        void Retry();
        bool RequestClose();
        // 호스트에서 보관본을 버리겠다는 사용자의 선택을 확인한 다음에만 부른다.
        bool DiscardParked();
        bool Save();
        bool SaveAs(const QString& Path = {});
        bool Undo();
        bool Redo();
        bool Find();
        bool CanFind() const;
        bool SearchFor(const QString& Text);
        quint64 Send(QJsonObject Request);
        void ConfigureBook(QJsonObject Config);
        void AcknowledgeBook(QString Binding, int Seq);
        plugins::PluginViewerDetails Details() const;

    signals:
        void bookChanged(QJsonObject State);
        void bookReleased(bool Closed);
        void changed();
        void activated();
        void closeRequested();
        void returnFocusRequested();
        void tabKeyRequested(int Step);

    protected:
        void showEvent(QShowEvent* Event) override;
        void hideEvent(QHideEvent* Event) override;

    private:
        friend class DocumentTabs;
        friend struct BookTestSurface;
        friend struct DocumentTabProbe;
        DocumentTab(DocumentTabs* Owner, storage::Locator At, QString SessionId, QWidget* Parent, TabResolver Resolve);
        void start();
        void attach(plugins::HostedViewerSession::DocumentInput Input);
        void refresh();
        void failure(const QString& Code);
        void release(State Next);
        void notify();
        bool park(bool Evict);
        bool closeSession(bool OnlyClean);
        void applySession(const QJsonObject& Record);
        void settle(const plugins::PluginViewerDetails& Details);
        void checkOriginal();
        bool active() const;
        void checkpoint();

        QPointer<DocumentTabs> owner_;
        storage::Locator at_;
        TabResolver resolve_;
        std::stop_source stop_;
        QtPluginViewerSurface* surface_ = nullptr;
        fm::ui::StatusBand* notice_ = nullptr;
        QString session_, error_, document_, name_, recoveryRoot_, reason_;
        void syncBook();
        QJsonObject record_, bookConfig_, bookState_;
        bool configurePending_ = false;
        int bookAck_ = 0;
        QSet<QString> retiredBindings_;
        State state_ = State::Dormant;
        quint64 hidden_ = 0, request_ = 0, operation_ = 0, lastCommand_ = 0;
        bool dirty_ = false, parkable_ = false, running_ = false, focus_ = false;
        bool evicting_ = false, waiting_ = false, blocked_ = false, closing_ = false;
        bool refused_ = false, onlyClean_ = false;
        bool discard_ = false, known_ = false, retiring_ = false, retired_ = false, recovered_ = false;
        bool inspecting_ = false, reopenOriginal_ = false, retryAfterCheck_ = false;
        bool checking_ = false, external_ = false, readonly_ = false;
        qint64 checkedSize_ = -1, checkedStamp_ = -1;
        QElapsedTimer elapsed_, checked_;
        QTimer checkpoint_;
    };
}
