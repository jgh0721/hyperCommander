#pragma once
#include "recycleProvider.hpp"
#include "recycleView.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <QPointer>
#include <functional>

class CFSModel;
class CmpPanel;
class QModelIndex;
namespace hc::ui { struct RecycleNotice; struct RecycleTotals; struct RecycleEntry; }

namespace hc::recycle
{
    // 휴지통 화면이 프로그램에 바라는 것. 창 · 작업 줄 · 선택을 직접 알지 않는다.
    class Host
    {
    public:
        virtual ~Host() = default;
        virtual QWidget* Window() const = 0;
        virtual CmpPanel* ActivePanel() const = 0;
        virtual CmpPanel* OtherPanel() const = 0;
        virtual CFSModel* Model(CmpPanel* Panel) const = 0;
        // 표시한 항목. 없으면 커서가 있는 항목( ".." 는 빠진다 ).
        virtual std::vector<hc::storage::EntrySnapshot> Selection(const QModelIndex& Index) const = 0;
        virtual bool HasSelection() const = 0;
        // 고른 항목 수. 목록 전체를 고른 큰 폴더에서는 Selection() 이 앞쪽 일부만 돌려준다.
        virtual std::uint64_t SelectionCount(const QModelIndex& Index) const = 0;
        virtual hc::ui::RecycleEntry Describe(const hc::storage::EntrySnapshot& Entry) const = 0;
        virtual hc::storage::Result<std::string> Submit(hc::operations::FileOperationRequest Request, std::vector<hc::storage::Locator> Affected,
            std::function<void(const hc::operations::JobResult&)> Done) = 0;
        // 일반 목록에서 고른 항목을 휴지통으로 보낸다. 확인은 이미 받았다.
        virtual void Send(const QModelIndex& Index, bool AllowReadOnly, std::function<void(const hc::operations::JobResult&)> Done) = 0;
        // 끌어다 놓은 파일을 휴지통으로 보낸다.
        virtual void SendPaths(const QStringList& Paths, bool AllowReadOnly, std::function<void(const hc::operations::JobResult&)> Done) = 0;
        // 일반 삭제 대화상자.
        virtual void PromptDelete(const QModelIndex& Index) = 0;
        virtual void Message(const QString& Text) = 0;
    };

    // 바뀐 휴지통을 보고 있는 목록( 드라이브 하나 · 모든 드라이브 )을 다시 읽게 할 위치.
    std::vector<hc::storage::Locator> BinLocations(const QString& Volume);

    class RecycleUi final : public QObject
    {
        Q_OBJECT
    public:
        RecycleUi(std::unique_ptr<Host> Value, QObject* Parent);
        ~RecycleUi() override;
        using Completion = std::function<void(const hc::operations::JobResult&)>;
        Completion WhileOpen(Completion Done)
        {
            return [Ui = QPointer<RecycleUi>(this), Done = std::move(Done)](const hc::operations::JobResult& Result) {
                if (Ui && Done) Done(Result);
            };
        }

        static bool Handles(const QString& Id) { return Id.startsWith(QLatin1String("hc.recycle.")); }
        bool CanInvoke(const QString& Id) const;
        bool Invoke(const QString& Id, const QModelIndex& Index);

        // 활성 패널이 휴지통이어서 이 명령을 막는가. 막았으면 이유를 알린다.
        bool Blocks(const QString& Id) const;
        bool RefuseIfBlocked(const QString& Id);
        // 반대 패널이 휴지통인가( 기능 키 줄의 '이동' 이 '휴지통으로' 가 된다 ).
        bool OtherIsBin() const;
        bool ActiveIsList() const;

        // 복사 · 이동 · 삭제 명령이 휴지통에 걸리면 여기서 끝낸다. 그대로 진행해도 되면 false 다.
        bool Intercept(const QString& Id, const QModelIndex& Index);
        // 휴지통을 보고 있는 Panel 에 놓은 파일을 휴지통으로 보낸다.
        using Recheck = std::function<void(std::function<void()>)>;
        void Drop(CmpPanel* Panel, const QStringList& Paths, std::function<void()> Completed = {}, Recheck Check = {});

    private:
        struct Batch;
        CFSModel* activeModel() const;
        PanelView activeView() const;
        QString currentVolume() const;
        QString placeText(const PanelView& View) const;
        void notice(CmpPanel* Panel, hc::ui::RecycleNotice Value);
        void open(const QString& Location);
        void restore(std::vector<hc::storage::EntrySnapshot> Entries, hc::operations::ConflictPolicy Conflict);
        void restoreTo(std::vector<hc::storage::EntrySnapshot> Entries);
        void restoreAll();
        void restoreFolder();
        void restoreUnknown();
        void empty(bool Everywhere);
        void purge(const QModelIndex& Index);
        void elevate();
        void openOriginal(const QModelIndex& Index);
        // Paths 가 있으면 끌어다 놓은 파일, 없으면 활성 패널의 선택이다. Bin 은 휴지통을 보고 있는 패널이다.
        void send(CmpPanel* Bin, const QModelIndex& Index, const QStringList& Paths, std::function<void()> Completed = {}, Recheck Check = {});
        void start(std::vector<hc::operations::FileOperationRequest> Requests, std::shared_ptr<Batch> Work);
        void finish(const std::shared_ptr<Batch>& Work);
        std::vector<hc::storage::Locator> affected(const hc::operations::FileOperationRequest& Request) const;
        void failed(const QString& Title, const hc::storage::Error& Error);
        hc::operations::ConflictPolicy conflictSetting() const;
        // 작업 스레드에서 Work 를 돌리고 결과를 화면 스레드의 Done 에 준다.
        template<class T> void background(std::function<T()> Work, std::function<void(T)> Done);

        std::unique_ptr<Host> host_;
        QString restored_;                      // 결과 안내의 '원래 위치 열기' 가 보여 줄 항목
        QString sent_;                          // 결과 안내의 '휴지통 열기' 가 열 드라이브
        std::stop_source stop_;
        bool busy_ = false;                     // 목록을 세거나 승인을 기다리는 중
    };

    // 설정 값( ask · keepBoth · replace · skip )을 작업의 충돌 처리로 바꾼다.
    hc::operations::ConflictPolicy ConflictOf(const QString& Text);
}
