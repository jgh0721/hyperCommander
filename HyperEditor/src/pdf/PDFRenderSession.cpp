#include "pdf/PDFRenderSession.h"
#include "UniqueLibs/document/imagePerformance.hpp"

#include <fpdf_edit.h>
#include <fpdf_progressive.h>
#include <fpdf_text.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QObject>
#include <QTemporaryFile>
#include <QTransform>
#include <QVariant>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using Request = PDFRenderSession::Request;
using Rendered = PDFRenderSession::Rendered;
using Match = PDFRenderSession::Match;
using Found = PDFRenderSession::Found;
using Rank = PDFRenderSession::Rank;
using State = PDFRenderSession::State;

namespace
{
    // 화면 스레드가 문 앞에서 기다리는 시간의 목표 상한.
    constexpr qint64 SliceMs = 8;
    // 열어 두는 쪽. 풀린 이미지가 이만큼을 넘는 쪽은 마지막 하나만 남긴다.
    constexpr qsizetype OpenPages = 4;
    constexpr qint64 OpenPageBytes = 96ll * 1024 * 1024;

    // 아래 둘은 끝나 가는 프로세스에서도 작업 스레드가 볼 수 있으므로 없애지 않는다.
    struct Gate
    {
        std::recursive_mutex mutex_;
        std::atomic<int> waiting_{0};
    };
    // 이 코드를 정적으로 넣은 모듈이 한 프로세스에 둘이어도(실행 파일과 HyperViewer.dll) pdfium.dll 은 하나다.
    // 그래서 문도 둘이 함께 쓰는 QCoreApplication 에 걸어 하나만 둔다. 작업 스레드보다 화면 스레드가 늘 먼저 부른다.
    Gate& gate()
    {
        static auto& Instance = []() -> Gate& {
            constexpr auto Name = "hc.pdfiumGate";
            auto* App = QCoreApplication::instance();
            if (auto* Known = App ? static_cast<Gate*>(App->property(Name).value<void*>()) : nullptr) return *Known;
            auto* Fresh = new Gate;
            if (App) App->setProperty(Name, QVariant::fromValue(static_cast<void*>(Fresh)));
            return *Fresh;
        }();
        return Instance;
    }

    /// 작업 스레드가 쥐는 문. 기다리는 화면 스레드가 있으면 먼저 보낸다: 잠금은 공정하지 않아서
    /// 놓자마자 다시 쥐면 화면 스레드가 계속 밀린다.
    class WorkerGate final
    {
    public:
        WorkerGate()
        {
            auto& Shared = gate();
            for (int Waiting; (Waiting = Shared.waiting_.load()) > 0;) Shared.waiting_.wait(Waiting);
            Shared.mutex_.lock();
        }
        ~WorkerGate() { gate().mutex_.unlock(); }
        WorkerGate(const WorkerGate&) = delete;
        WorkerGate& operator=(const WorkerGate&) = delete;
    };
}

PdfiumLock::PdfiumLock(Mode Mode)
{
    auto& Shared = gate();
    held_ = Shared.mutex_.try_lock();
    if (held_ || Mode == Try) return;
    ++Shared.waiting_;
    Shared.mutex_.lock();
    held_ = true;
    --Shared.waiting_;
    Shared.waiting_.notify_all();
}

PdfiumLock::~PdfiumLock()
{
    if (held_) gate().mutex_.unlock();
}

struct PDFRenderSession::State
{
    struct Search
    {
        quint64 id_ = 0;
        QString text_;
        int next_ = 0;
        int pages_ = 0;
        int total_ = 0;
        bool hit_ = false;
    };
    struct OpenPage
    {
        int index_ = -1;
        FPDF_PAGE page_ = nullptr;
        qint64 bytes_ = 0;
    };

    // ── Worker::mutex_ 가 지킨다 ──
    QObject* receiver_ = nullptr;
    std::function<void()> notify_;
    QString trace_;
    QByteArray bytes_;
    std::shared_ptr<QTemporaryFile> backing_;
    quint64 source_ = 0;
    QList<Request> queue_;
    std::optional<Request> running_;
    QList<Rendered> rendered_;
    std::optional<Search> search_;
    quint64 searches_ = 0;
    Found found_;
    int sizesNext_ = 0, sizesEnd_ = 0;
    QList<QSizeF> sizes_;
    bool releasePages_ = false;
    bool notified_ = false;
    bool closed_ = false;

    // 그리는 도중에 잠그지 않고 본다: 그리던 조각을 버릴 것인가, 지금 보이는 조각인가.
    std::atomic_bool stop_{false};
    std::atomic_bool urgent_{false};

    // ── 문을 쥔 작업 스레드만 만진다 ──
    FPDF_DOCUMENT document_ = nullptr;
    quint64 opened_ = 0;
    QByteArray openBytes_;
    std::shared_ptr<QTemporaryFile> openBacking_;
    QList<OpenPage> pages_;
};

namespace
{
    // 급한 순서. 첫 찾기 결과는 미리 그리기보다 먼저, 나머지 찾기는 그 뒤다.
    enum class Step { Close, Visible, FirstMatch, Release, Ahead, Search, Sizes, Thumbnail, None };

    struct Worker
    {
        std::mutex mutex_;
        std::condition_variable wake_;
        std::vector<std::shared_ptr<State>> sessions_;
        bool running_ = false;
    };
    Worker& worker() { static auto& Instance = *new Worker; return Instance; }

    Step nextStep(const State& Session)
    {
        if (Session.closed_) return Step::Close;
        const auto Queued = Session.queue_.isEmpty() ? Step::None
            : Session.queue_.first().rank_ == Rank::Visible ? Step::Visible
            : Session.queue_.first().rank_ == Rank::Ahead ? Step::Ahead : Step::Thumbnail;
        auto Best = Queued;
        if (Session.search_) Best = std::min(Best, Session.search_->hit_ ? Step::Search : Step::FirstMatch);
        if (Session.releasePages_) Best = std::min(Best, Step::Release);
        if (Session.sizesNext_ < Session.sizesEnd_) Best = std::min(Best, Step::Sizes);
        return Best;
    }

    bool visibleWaits()
    {
        auto& Shared = worker();
        std::lock_guard Guard(Shared.mutex_);
        return std::ranges::any_of(Shared.sessions_, [](const auto& Session) { return nextStep(*Session) <= Step::Visible; });
    }

    // Worker::mutex_ 를 쥔 채 부른다. 받는 쪽은 닫을 때 같은 잠금으로 지워지므로 없어진 뒤에 부르는 일이 없다.
    void post(State& Session)
    {
        if (Session.notified_ || !Session.receiver_) return;
        Session.notified_ = true;
        QMetaObject::invokeMethod(Session.receiver_, Session.notify_, Qt::QueuedConnection);
    }

    void closePages(State& Session)
    {
        for (const auto& Page : std::as_const(Session.pages_)) FPDF_ClosePage(Page.page_);
        Session.pages_.clear();
    }

    void closeDocument(State& Session)
    {
        closePages(Session);
        if (Session.document_) FPDF_CloseDocument(Session.document_);
        Session.document_ = nullptr;
        Session.openBytes_.clear();
        Session.openBacking_.reset();
    }

    bool openDocument(State& Session)
    {
        QByteArray Bytes;
        std::shared_ptr<QTemporaryFile> Backing;
        quint64 Source = 0;
        {
            std::lock_guard Guard(worker().mutex_);
            Bytes = Session.bytes_; Backing = Session.backing_; Source = Session.source_;
        }
        if (Session.opened_ == Source) return Session.document_ != nullptr;
        WorkerGate Hold;
        closeDocument(Session);
        Session.opened_ = Source;
        Session.openBytes_ = Bytes;
        Session.openBacking_ = Backing;
        Session.document_ = Backing ? FPDF_LoadDocument(Backing->fileName().toUtf8().constData(), nullptr)
            : FPDF_LoadMemDocument64(Session.openBytes_.constData(), Session.openBytes_.size(), nullptr);
        return Session.document_ != nullptr;
    }

    // 쪽을 열어 두면 PDFium 이 그 쪽의 분석 결과와 풀린 이미지를 함께 붙들어 다음 조각이 바로 그려진다.
    qint64 imageBytes(FPDF_PAGE Page)
    {
        qint64 Bytes = 0;
        for (int Index = 0, Count = FPDFPage_CountObjects(Page); Index < Count; ++Index) {
            const auto Object = FPDFPage_GetObject(Page, Index);
            unsigned Width = 0, Height = 0;
            if (Object && FPDFPageObj_GetType(Object) == FPDF_PAGEOBJ_IMAGE && FPDFImageObj_GetImagePixelSize(Object, &Width, &Height))
                Bytes += qint64(Width) * Height * 4;
        }
        return Bytes;
    }

    FPDF_PAGE openPage(State& Session, int Index)
    {
        const auto Known = std::ranges::find(Session.pages_, Index, &State::OpenPage::index_);
        if (Known != Session.pages_.end()) {
            std::rotate(Session.pages_.begin(), Known, Known + 1);
            return Session.pages_.first().page_;
        }
        const auto Page = FPDF_LoadPage(Session.document_, Index);
        if (!Page) return nullptr;
        Session.pages_.prepend({Index, Page, imageBytes(Page)});
        qint64 Bytes = 0;
        for (qsizetype At = 0; At < Session.pages_.size(); ++At) {
            Bytes += Session.pages_[At].bytes_;
            if (At == 0 || (At < OpenPages && Bytes <= OpenPageBytes)) continue;
            Bytes -= Session.pages_[At].bytes_;
            FPDF_ClosePage(Session.pages_[At].page_);
            Session.pages_.removeAt(At--);
        }
        return Page;
    }

    struct SlicePause : IFSDK_PAUSE
    {
        QElapsedTimer clock_;
        const std::atomic_bool& stop_;
        explicit SlicePause(const std::atomic_bool& Stop) : IFSDK_PAUSE{}, stop_(Stop)
        {
            version = 1; user = this;
            NeedToPauseNow = [](IFSDK_PAUSE* Self) -> FPDF_BOOL {
                const auto* Pause = static_cast<SlicePause*>(Self);
                return Pause->clock_.elapsed() >= SliceMs || Pause->stop_.load(std::memory_order_relaxed)
                    || gate().waiting_.load(std::memory_order_relaxed) > 0;
            };
        }
    };

    /// 끝까지 갔으면 true. 그리지 못한 쪽이면 Images 가 비어 있고, 도중에 그만두면 false 다.
    bool draw(State& Session, const Request& Job, QList<QImage>& Images)
    {
        std::optional<hc::document::ImageTraceSpan> Trace;
        if (Job.rank_ == Rank::Visible) Trace.emplace("pdf.render", Session.trace_);
        QRect Area;
        for (const auto& Tile : Job.tiles_) Area |= Tile;
        Area = Area.adjusted(-PDFRenderSession::Bleed, -PDFRenderSession::Bleed, PDFRenderSession::Bleed, PDFRenderSession::Bleed)
            & QRect(QPoint(), Job.pixels_);
        if (!openDocument(Session)) return true;
        if (Session.stop_) return false;
        FPDF_PAGE Page = nullptr;
        { WorkerGate Hold; Page = openPage(Session, Job.page_); }
        QImage Canvas(Area.size(), QImage::Format_ARGB32);
        if (!Page || Canvas.isNull()) return true;
        Canvas.fill(Qt::white);

        SlicePause Pause(Session.stop_);
        FPDF_BITMAP Bitmap = nullptr;
        int Status = FPDF_RENDER_FAILED;
        {
            WorkerGate Hold;
            Bitmap = FPDFBitmap_CreateEx(Canvas.width(), Canvas.height(), FPDFBitmap_BGRA, Canvas.bits(), int(Canvas.bytesPerLine()));
            Pause.clock_.start();
            // 쪽 전체의 크기와 자리는 그대로 두고 비트맵만 잘라 낸다. 조각이 달라도 같은 픽셀이 나온다.
            if (Bitmap) Status = FPDF_RenderPageBitmap_Start(Bitmap, Page, -Area.x(), -Area.y(), Job.pixels_.width(), Job.pixels_.height(),
                0, FPDF_ANNOT | FPDF_PRINTING, &Pause);
        }
        while (Status == FPDF_RENDER_TOBECONTINUED && !Session.stop_ && (Session.urgent_ || !visibleWaits())) {
            WorkerGate Hold;
            Pause.clock_.restart();
            Status = FPDF_RenderPage_Continue(Page, &Pause);
        }
        {
            WorkerGate Hold;
            FPDF_RenderPage_Close(Page);
            if (Bitmap) FPDFBitmap_Destroy(Bitmap);
        }
        if (Status == FPDF_RENDER_TOBECONTINUED) return false;
        if (Status != FPDF_RENDER_DONE) return true;

        // 흰 바탕 위에 그렸으므로 알파는 모두 255 다.
        Canvas.reinterpretAsFormat(QImage::Format_RGB32);
        for (const auto& Tile : Job.tiles_) {
            auto Piece = Tile == Area ? std::exchange(Canvas, {}) : Canvas.copy(Tile.translated(-Area.topLeft()));
            if (Job.rotation_ != 0) Piece = Piece.transformed(QTransform().rotate(Job.rotation_));
            if (Piece.isNull()) { Images.clear(); return true; }
            Images.append(std::move(Piece));
        }
        return true;
    }

    void render(State& Session, const Request& Job)
    {
        Rendered Done{Job, {}};
        const bool Finished = draw(Session, Job, Done.images_);
        std::lock_guard Guard(worker().mutex_);
        const auto Left = std::exchange(Session.running_, {});
        if (Session.closed_) return;
        if (Finished) { Session.rendered_.append(std::move(Done)); post(Session); }
        else if (!Session.stop_) {
            // 급한 일에 자리를 내줬다. 같은 급의 맨 앞에서 다시 기다린다.
            const auto At = std::ranges::find_if(Session.queue_, [&](const Request& Item) { return Item.rank_ >= Left->rank_; });
            Session.queue_.insert(At, *Left);
        }
    }

    QList<Match> searchPage(State& Session, int Index, const QString& Text)
    {
        QList<Match> Matches;
        FPDF_PAGE Page = nullptr;
        bool Kept = false;
        {
            WorkerGate Hold;
            const auto Known = std::ranges::find(Session.pages_, Index, &State::OpenPage::index_);
            Kept = Known != Session.pages_.end();
            Page = Kept ? Known->page_ : FPDF_LoadPage(Session.document_, Index);
        }
        if (!Page) return Matches;
        FPDF_TEXTPAGE Body = nullptr;
        { WorkerGate Hold; Body = FPDFText_LoadPage(Page); }
        WorkerGate Hold;
        const auto Search = Body ? FPDFText_FindStart(Body, reinterpret_cast<FPDF_WIDESTRING>(Text.utf16()), 0, 0) : nullptr;
        while (Search && FPDFText_FindNext(Search)) {
            Match Item{Index, FPDFText_GetSchResultIndex(Search), FPDFText_GetSchCount(Search), {}};
            for (int At = 0, Count = FPDFText_CountRects(Body, Item.start_, Item.count_); At < Count; ++At) {
                double Left = 0, Top = 0, Right = 0, Bottom = 0;
                if (FPDFText_GetRect(Body, At, &Left, &Top, &Right, &Bottom)) Item.rects_.append(QRectF(Left, Bottom, Right - Left, Top - Bottom));
            }
            if (Item.start_ >= 0 && Item.count_ > 0) Matches.append(std::move(Item));
        }
        if (Search) FPDFText_FindClose(Search);
        if (Body) FPDFText_ClosePage(Body);
        if (!Kept) FPDF_ClosePage(Page);
        return Matches;
    }

    void search(State& Session)
    {
        const bool Open = openDocument(Session);
        QElapsedTimer Clock; Clock.start();
        do {
            State::Search Job;
            {
                std::lock_guard Guard(worker().mutex_);
                if (!Session.search_ || Session.closed_) return;
                Job = *Session.search_;
            }
            auto Matches = Open ? searchPage(Session, Job.next_, Job.text_) : QList<Match>{};
            std::lock_guard Guard(worker().mutex_);
            if (!Session.search_ || Session.search_->id_ != Job.id_) return;
            auto& Current = *Session.search_;
            Current.next_ = (Current.next_ + 1) % Current.total_;
            Session.found_.pages_ = ++Current.pages_;
            Session.found_.done_ = Current.pages_ >= Current.total_;
            const bool Report = !Matches.isEmpty() || Session.found_.done_;
            Current.hit_ |= !Matches.isEmpty();
            Session.found_.matches_ += std::move(Matches);
            if (Session.found_.done_) Session.search_.reset();
            if (Report) post(Session);
        } while (Clock.elapsed() < SliceMs && !visibleWaits());
    }

    void measure(State& Session)
    {
        const bool Open = openDocument(Session);
        std::unique_lock Guard(worker().mutex_);
        const int First = Session.sizesNext_, End = std::min(Session.sizesEnd_, First + 128);
        const auto Source = Session.source_;
        Guard.unlock();
        QList<QSizeF> Sizes;
        if (Open) {
            WorkerGate Hold;
            for (int Page = First; Page < End; ++Page) {
                FS_SIZEF Size{};
                Sizes.append(FPDF_GetPageSizeByIndexF(Session.document_, Page, &Size) ? QSizeF(Size.width, Size.height) : QSizeF());
            }
        }
        Guard.lock();
        if (Session.closed_ || Session.source_ != Source || Session.sizesNext_ != First) return;
        Session.sizes_ += Sizes;
        Session.sizesNext_ = Open ? End : Session.sizesEnd_;
        if (Session.sizesNext_ >= Session.sizesEnd_) post(Session);
    }

    void run()
    {
        auto& Shared = worker();
        std::unique_lock Lock(Shared.mutex_);
        for (;;) {
            auto Chosen = Shared.sessions_.end();
            auto Best = Step::None;
            for (auto At = Shared.sessions_.begin(); At != Shared.sessions_.end(); ++At)
                if (const auto Next = nextStep(**At); Next < Best) { Best = Next; Chosen = At; }
            if (Best == Step::None) {
                if (Shared.sessions_.empty()) { Shared.running_ = false; return; }
                Shared.wake_.wait(Lock);
                continue;
            }
            auto Session = *Chosen;
            // 급한 정도가 같은 문서끼리는 번갈아 한다.
            std::rotate(Chosen, Chosen + 1, Shared.sessions_.end());
            Request Job;
            if (Best == Step::Close) Shared.sessions_.pop_back();
            else if (Best == Step::Release) Session->releasePages_ = false;
            else if (Best == Step::Visible || Best == Step::Ahead || Best == Step::Thumbnail) {
                Job = Session->queue_.takeFirst();
                Session->running_ = Job;
                Session->stop_ = false;
                Session->urgent_ = Best == Step::Visible;
            }
            Lock.unlock();
            switch (Best) {
                case Step::Close: { WorkerGate Hold; closeDocument(*Session); break; }
                case Step::Release: { WorkerGate Hold; closePages(*Session); break; }
                case Step::FirstMatch: case Step::Search: search(*Session); break;
                case Step::Sizes: measure(*Session); break;
                default: render(*Session, Job); break;
            }
            Session.reset();
            Lock.lock();
        }
    }

    // Worker::mutex_ 를 쥔 채 부른다. 스레드는 첫 일이 생길 때 시작하고 마지막 문서가 닫히면 스스로 끝난다.
    // C 런타임이 스레드가 도는 동안 이 모듈을 붙들고 있으므로 플러그인이 먼저 내려가도 안전하다.
    void wake()
    {
        auto& Shared = worker();
        if (Shared.running_) { Shared.wake_.notify_one(); return; }
        try { std::thread(run).detach(); Shared.running_ = true; }
        catch (const std::system_error&) {}   // 다음 요청 때 다시 시작해 본다.
    }
}

PDFRenderSession::PDFRenderSession(QObject* Receiver, std::function<void()> Notify, const QString& TracePath)
    : state_(std::make_shared<State>())
{
    state_->receiver_ = Receiver;
    state_->trace_ = TracePath;
    state_->notify_ = [Weak = std::weak_ptr(state_), Notify = std::move(Notify)] {
        const auto Session = Weak.lock();
        if (!Session) return;
        {
            std::lock_guard Guard(worker().mutex_);
            if (Session->closed_) return;
            Session->notified_ = false;
        }
        Notify();
    };
    std::lock_guard Guard(worker().mutex_);
    worker().sessions_.push_back(state_);
}

PDFRenderSession::~PDFRenderSession()
{
    auto& Shared = worker();
    // 결과와 문서 바이트는 잠금 밖에서 놓는다.
    QList<Rendered> Results;
    std::function<void()> Notify;
    std::unique_lock Guard(Shared.mutex_);
    state_->closed_ = true;
    state_->stop_ = true;
    state_->receiver_ = nullptr;
    state_->queue_.clear();
    state_->search_.reset();
    Results.swap(state_->rendered_);
    Notify.swap(state_->notify_);
    if (Shared.running_) Shared.wake_.notify_one();
    else std::erase(Shared.sessions_, state_);
    Guard.unlock();
}

void PDFRenderSession::SetSource(const QByteArray& Bytes, std::shared_ptr<QTemporaryFile> Backing)
{
    std::lock_guard Guard(worker().mutex_);
    state_->bytes_ = Bytes;
    state_->backing_ = std::move(Backing);
    ++state_->source_;
    state_->stop_ = true;
    state_->queue_.clear();
    state_->sizes_.clear();
    state_->sizesNext_ = state_->sizesEnd_ = 0;
}

void PDFRenderSession::SetRenders(QList<Request> Requests)
{
    std::lock_guard Guard(worker().mutex_);
    auto& Session = *state_;
    if (Session.running_ && !Session.stop_) {
        auto& Running = *Session.running_;
        const auto Shares = [&](const Request& Item) {
            return Item.SamePicture(Running) && std::ranges::any_of(Item.tiles_, [&](const QRect& Tile) { return Running.tiles_.contains(Tile); });
        };
        const bool Wanted = std::ranges::any_of(Requests, Shares);
        const bool Urgent = std::ranges::any_of(Requests, [](const Request& Item) { return Item.rank_ == Rank::Visible; });
        const bool Helps = std::ranges::any_of(Requests, [&](const Request& Item) { return Item.rank_ == Rank::Visible && Shares(Item); });
        if (!Wanted || (Urgent && !Helps)) Session.stop_ = true;
        else {
            if (Helps) { Running.rank_ = Rank::Visible; Session.urgent_ = true; }
            for (auto& Item : Requests)
                if (Item.SamePicture(Running)) Item.tiles_.removeIf([&](const QRect& Tile) { return Running.tiles_.contains(Tile); });
        }
    }
    Requests.removeIf([](const Request& Item) { return Item.tiles_.isEmpty(); });
    Session.queue_ = std::move(Requests);
    if (!Session.queue_.isEmpty()) wake();
}

void PDFRenderSession::StartSearch(const QString& Text, int FirstPage, int PageCount)
{
    std::lock_guard Guard(worker().mutex_);
    state_->found_ = {};
    if (PageCount <= 0) { state_->search_.reset(); return; }
    state_->search_ = State::Search{++state_->searches_, Text, std::clamp(FirstPage, 0, PageCount - 1), 0, PageCount, false};
    wake();
}

void PDFRenderSession::CancelSearch()
{
    std::lock_guard Guard(worker().mutex_);
    state_->search_.reset();
    state_->found_ = {};
}

void PDFRenderSession::RequestPageSizes(int PageCount)
{
    std::lock_guard Guard(worker().mutex_);
    state_->sizes_.clear();
    state_->sizesNext_ = 0;
    state_->sizesEnd_ = PageCount;
    wake();
}

void PDFRenderSession::ReleasePages()
{
    std::lock_guard Guard(worker().mutex_);
    if (!worker().running_) return;
    state_->releasePages_ = true;
    wake();
}

QList<Rendered> PDFRenderSession::TakeRendered()
{
    std::lock_guard Guard(worker().mutex_);
    return std::exchange(state_->rendered_, {});
}

Found PDFRenderSession::TakeFound()
{
    std::lock_guard Guard(worker().mutex_);
    auto Result = state_->found_;
    state_->found_.matches_.clear();
    return Result;
}

QList<QSizeF> PDFRenderSession::TakePageSizes()
{
    std::lock_guard Guard(worker().mutex_);
    if (state_->sizesNext_ < state_->sizesEnd_) return {};
    return std::exchange(state_->sizes_, {});
}

bool PDFRenderSession::WorkerActive()
{
    std::lock_guard Guard(worker().mutex_);
    return worker().running_;
}
