#pragma once
#include "quickFindSettings.hpp"
#include "indexSearchSession.hpp"
#include "HyperIndexer/query/searchExpression.hpp"
#include "indexEngine.hpp"
#include "inputGate.hpp"
#include "storageProviders.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QDir>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrent>
#include <deque>
#include <functional>
#include <utility>

namespace hc::search {
// One SDK query lives in its own helper. The bounded shared pool also bounds
// native calls left running by cancelled searches (notably disconnected UNC).
class EverythingSession final : public QObject {
public:
    using Entries = std::vector<storage::EntrySnapshot>;
    using TagLookup = std::function<QList<meta::ReadResult>(const QStringList&, const QStringList&, std::stop_token)>;
    TagLookup tags_;
    std::function<void(Entries)> append_;
    std::function<void(const QString&)> status_;
    EverythingSession(QObject* Parent, std::shared_ptr<storage::IStorageProvider> Local,
        std::shared_ptr<storage::IStorageProvider> Smb)
        : QObject(Parent), local_(std::move(Local)), smb_(std::move(Smb))
    {
        setObjectName("hc.everything.session");
        flush_.setSingleShot(true);
        connect(&flush_, &QTimer::timeout, this, [this] { publish(); });
        // 본문 검색의 근사 건수("약 N건"): 결과 표시가 밀려 페이지 받기를 쉬는 동안에도 건수 확정을 알 수 있게, 한 행짜리 페이지를
        // 이 간격으로 받아 건수만 새로 본다(250 ms보다 촘촘하게 묻지 않는다). 확정되거나 검색이 바뀌거나 취소되면 멈춘다.
        count_.setSingleShot(true);
        count_.setInterval(500);
        connect(&count_, &QTimer::timeout, this, [this] {
            if (cancelled_ || !approximate_ || inputDone_) return;
            probe_ = true;
            readIndexPage();
        });
    }
    ~EverythingSession() override { Cancel(); }
    void Start(const QString& Query, const QString& Match, int Interval, const QString& Helper = {}, const QString& Engine = "everything")
    {
        interval_ = Interval; query_ = Query; lastFlush_.start();
        const auto Options = index::SearchOptions();
        const auto PageSize = qBound(1, Options["pageSize"].toInt(1000), 1000);
        hideInaccessible_ = Options["hideInaccessible"].toBool(true);
        auto Mode = Match;
        if (Options["syntax"] == "everything") Mode = "everything";
        else if (Options["endMatch"] != "full" && quickfind::MatchKind(Mode) == "ends") Mode.replace("ends", "endstem");
        else if (Query.contains(QRegularExpression(QStringLiteral("(?:^|\\s)(?:ext|size|dm|path):"), QRegularExpression::CaseInsensitiveOption)))
            Mode = "syntax";
        if (Helper.isEmpty() && Engine != "everything") {
            native_ = true;
            allowFallback_ = Engine == "auto";
            next_ = Query.startsWith("content:", Qt::CaseInsensitive)
                ? index::SearchRequest{Query.mid(8), "content", {}, 0, quint32(PageSize)} : index::SearchRequest{Query, Mode, {}, 0, quint32(PageSize)};
            if (next_.match_ != "content") {
                filter_ = index::TagExpression::Parse(Query);
                if (!filter_.terms_.empty() || !filter_.valid_) {
                    allowFallback_ = false;
                    if (!filter_.valid_ || !tags_) { fail(index::TagSearchInputError()); return; }
                    next_ = {filter_.names_, "props", {}, 0, quint32(PageSize)};
                }
            }
            fallbackMatch_ = Match;
            readIndexPage();
            updateStatus();
            return;
        }
        process_ = new QProcess(this);
        process_->setProgram(Helper.isEmpty() ? QCoreApplication::applicationDirPath() + "/hc-search-index.exe" : Helper);
        process_->setArguments({"--quick-find-stream", Query, Mode == "syntax" ? Match : Mode});
        auto Environment = QProcessEnvironment::systemEnvironment();
        Environment.insert("HC_SEARCH_PAGE_SIZE", QString::number(PageSize));
        process_->setProcessEnvironment(Environment);
        connect(process_, &QProcess::readyReadStandardOutput, this, [this] { receive(); });
        connect(process_, &QProcess::readyReadStandardError, this, [this] { process_->readAllStandardError(); });
        connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError Error) {
            if (Error == QProcess::FailedToStart) fail(tr("검색 도우미를 시작할 수 없습니다."));
        });
        connect(process_, &QProcess::finished, this, [this](int Code, QProcess::ExitStatus Exit) {
            receive();
            if (!cancelled_ && failure_.isEmpty() && (Code || Exit != QProcess::NormalExit || !ended_ || !buffer_.isEmpty()))
                fail(tr("Everything 검색 응답이 완료되지 않았습니다. Everything 실행 상태를 확인하십시오."));
            inputDone_ = true; pump(); schedule(); updateStatus();
        });
        process_->start(); updateStatus();
        QTimer::singleShot(30000, this, [this] {
            if (!cancelled_ && !snapshot_ && !inputDone_) fail(tr("Everything 응답 대기 시간이 초과되었습니다."));
        });
    }
    void SetDisplayInterval(int Interval)
    {
        interval_ = Interval;
        if (!ready_.empty()) { flush_.stop(); schedule(); }
    }
    void Cancel()
    {
        if (cancelled_) return;
        cancelled_ = true; stop_.request_stop(); flush_.stop(); count_.stop();
        connection_.reset();
        pending_.clear(); ready_.clear();
        if (process_) {
            auto* Process = std::exchange(process_, nullptr); Process->disconnect(this); Process->setParent(nullptr);
            if (Process->state() == QProcess::NotRunning) Process->deleteLater();
            else { connect(Process, &QProcess::finished, Process, &QObject::deleteLater); Process->kill(); }
        }
    }
    bool Running() const { return !cancelled_ && (!inputDone_ || active_ || !pending_.empty() || !ready_.empty()); }
private:
    struct Prepared { Entries entries_; quint64 failed_ = 0; };
    static QThreadPool& workers()
    {
        static QThreadPool Pool; static const bool Initialized = [] { Pool.setMaxThreadCount(4); return true; }();
        Q_UNUSED(Initialized); return Pool;
    }
    void fail(const QString& Message)
    {
        if (cancelled_) return;
        failure_ = Message; inputDone_ = true;
        if (process_ && process_->state() != QProcess::NotRunning) process_->kill();
        updateStatus();
    }
    void readIndexPage()
    {
        if (!native_ || fetching_ || inputDone_ || cancelled_) return;
        const bool Probe = std::exchange(probe_, false);
        if (!Probe && (pending_.size() >= 512 || ready_.size() >= 512)) {
            if (approximate_ && !count_.isActive()) count_.start();
            return;
        }
        fetching_ = true;
        auto* Watcher = new QFutureWatcher<index::IndexPageResult>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
            fetching_ = false;
            auto Result = Watcher->result();
            auto& Page = Result.page_;
            Watcher->deleteLater();
            if (cancelled_) return;
            if (!Page && !snapshot_ && allowFallback_) {
                native_ = false;
                coverage_ = tr("Everything으로 전환 · %1").arg(Result.detail_);
                Start(query_, fallbackMatch_, interval_);
                return;
            }
            // 근사 건수는 확정될 때까지 페이지마다 달라질 수 있다. 정확한 건수가 바뀌면 결과 목록이 바뀐 것이다.
            if (!Page || (snapshot_ && (next_.revision_ != Page->revision_ || (!approximate_ && !Page->approximate_ && total_ != Page->total_)))
                || (next_.match_ != "props" && Page->rows_.empty() && next_.offset_ < Page->total_)) {
                fail(Result.detail_.isEmpty() ? tr("HC 색인기의 결과 페이지가 변경되었습니다. 검색을 다시 실행하세요.") : Result.detail_);
                return;
            }
            if (!snapshot_) coverage_ = Result.detail_;
            snapshot_ = true;
            total_ = Page->total_;
            approximate_ = Page->approximate_;
            next_.revision_ = Page->revision_;
            if (next_.match_ == "props") {
                sourceOffset_ = quint32(Page->total_);
                total_ = next_.offset_ + Page->rows_.size();
            }
            for (auto& Row : Page->rows_) {
                pendingBytes_ += Row.path_.size() * 2;
                pending_.push_back(std::move(Row.path_));
            }
            next_.offset_ += quint32(Page->rows_.size());
            inputDone_ = next_.offset_ >= total_ && !approximate_;
            if (inputDone_ || !approximate_) count_.stop();
            pump(); schedule(); updateStatus(); readIndexPage();
        });
        auto Query = next_;
        if (Query.match_ == "props") Query.offset_ = sourceOffset_;
        if (Probe) Query.limit_ = 1;
        Watcher->setFuture(QtConcurrent::run(&workers(), [Connection = connection_, Query, Token = stop_.get_token(), Filter = filter_, Lookup = tags_] {
            auto Result = index::ReadIndexPage(*Connection, Query, Token);
            if (Query.match_ == "props" && Result.page_ && !Token.stop_requested()) {
                auto& Rows = Result.page_->rows_;
                QStringList Paths;
                for (const auto& Row : std::as_const(Rows)) Paths.append(Row.path_);
                const auto Values = Lookup(Paths, Filter.Fields(), Token);
                if (Values.size() != Paths.size()) return index::IndexPageResult{};
                QList<index::SearchRow> Matches;
                for (int I = 0; I < Rows.size(); ++I)
                    if (Filter.Matches(Values[I]) && Values[I].key_.path_ == Paths[I]) Matches.append(Rows[I]);
                Rows = std::move(Matches);
            }
            return Result;
        }));
    }
    void receive()
    {
        if (cancelled_ || !process_) return;
        buffer_ += process_->readAllStandardOutput();
        for (;;) {
            const auto End = buffer_.indexOf('\n'); if (End < 0) break;
            if (End > 256 * 1024) { buffer_.clear(); fail(tr("검색 응답 메시지가 너무 큽니다.")); return; }
            const auto Line = buffer_.left(End); buffer_.remove(0, End + 1);
            QJsonParseError Error; const auto Doc = QJsonDocument::fromJson(Line, &Error);
            const auto Value = Doc.object();
            if (Error.error != QJsonParseError::NoError || !Doc.isObject() || Value["v"] != 1
                || !Value["seq"].isDouble() || Value["seq"].toDouble() != double(sequence_++) || ended_) {
                buffer_.clear(); fail(tr("검색 응답 형식이 올바르지 않습니다.")); return;
            }
            const auto Type = Value["type"].toString();
            if (Type == "started" && sequence_ == 1) continue;
            if (Type == "snapshot" && !snapshot_) {
                bool Ok = false; total_ = Value["total"].toString().toULongLong(&Ok);
                if (!Ok) { fail(tr("검색 결과 개수가 올바르지 않습니다.")); return; }
                snapshot_ = true;
            } else if (Type == "items" && snapshot_ && Value["paths"].isArray()) {
                const auto Paths = Value["paths"].toArray();
                if (Paths.isEmpty()) { fail(tr("빈 검색 응답 묶음입니다.")); return; }
                for (const auto& Item : Paths) {
                    const auto Path = Item.toString();
                    if (!Item.isString() || !QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) {
                        fail(tr("검색 결과 경로가 올바르지 않습니다.")); return;
                    }
                    ++received_;
                    if (!seen_.contains(Path)) { seen_.insert(Path); pending_.push_back(Path); pendingBytes_ += Path.size() * 2; }
                }
                acknowledgements_.push_back(sequence_ - 1);
            } else if (Type == "error" && snapshot_) {
                fail(tr("결과 수신 중 Everything 목록이 변경되었거나 페이지를 읽지 못했습니다. 검색을 다시 실행하십시오.")); return;
            } else if (Type == "end" && snapshot_) {
                bool Ok = false; const auto Count = Value["emitted"].toString().toULongLong(&Ok);
                if (!Ok || Count != received_ || Count != total_ || !Value["complete"].toBool()) { fail(tr("검색 결과의 종료 개수가 일치하지 않습니다.")); return; }
                ended_ = true;
            } else { fail(tr("예상하지 않은 검색 응답입니다.")); return; }
        }
        if (buffer_.size() > 256 * 1024) { buffer_.clear(); fail(tr("검색 응답 메시지가 너무 큽니다.")); return; }
        pump(); acknowledge(); schedule(); updateStatus();
    }
    void acknowledge()
    {
        if (native_) { readIndexPage(); return; }
        if (!process_ || pendingBytes_ > 4 * 1024 * 1024 || pending_.size() > 4096 || ready_.size() > 1024) return;
        while (!acknowledgements_.empty()) {
            const auto Seq = acknowledgements_.front(); acknowledgements_.pop_front();
            process_->write(QJsonDocument(QJsonObject{{"v", 1}, {"type", "ack"}, {"seq", double(Seq)}}).toJson(QJsonDocument::Compact) + '\n');
        }
    }
    void pump()
    {
        if (cancelled_) return;
        while (active_ < 4 && !pending_.empty() && ready_.size() < 1024) {
            QStringList Paths;
            const int BatchSize = published_ ? 128 : 16;
            while (Paths.size() < BatchSize && !pending_.empty()) {
                pendingBytes_ -= pending_.front().size() * 2; Paths.append(std::move(pending_.front())); pending_.pop_front();
            }
            ++active_;
            auto* Watcher = new QFutureWatcher<Prepared>(this);
            connect(Watcher, &QFutureWatcher<Prepared>::finished, this, [this, Watcher] {
                auto Result = Watcher->result(); Watcher->deleteLater(); --active_;
                if (cancelled_) return;
                skipped_ += Result.failed_;
                for (auto& Entry : Result.entries_) ready_.push_back(std::move(Entry));
                pump(); acknowledge(); schedule(); updateStatus();
            });
            const auto Local = local_, Smb = smb_; const auto Stop = stop_.get_token();
            Watcher->setFuture(QtConcurrent::run(&workers(), [Paths = std::move(Paths), Local, Smb, Stop, Hide = hideInaccessible_] {
                Prepared Result;
                QHash<QString, bool> Folders;
                for (const auto& Path : Paths) {
                    if (Stop.stop_requested()) break;
                    if (Hide && !index::CanListParent(Path, Folders)) { ++Result.failed_; continue; }
                    const auto Native = QDir::toNativeSeparators(Path);
                    const bool Network = Native.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive)
                        || (Native.startsWith("\\\\") && !Native.startsWith("\\\\?\\"));
                    storage::OperationContext Context; Context.stopToken_ = Stop; Context.workerRead_ = true;
                    auto Value = (Network ? Smb : Local)->Resolve({Network ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Native.toStdString()}, Context).get();
                    if (Value.HasValue()) {
                        // 위치가 곧 경로이면 표시만 둔다(FilesystemPath). 공급자가 경로를 바꿔 돌려준 경우에만 힌트로 남긴다.
                        auto& Entry = Value.Value(); auto Utf8 = Native.toStdString();
                        if (Entry.locator_.root_ == Utf8 && (Entry.locator_.kind_ == storage::LocatorKind::Local || Entry.locator_.kind_ == storage::LocatorKind::Smb))
                            Entry.locatorIsPath_ = true;
                        else Entry.hints_["filesystemPath"] = std::move(Utf8);
                        Result.entries_.push_back(std::move(Value.Value()));
                    } else ++Result.failed_;
                }
                return Result;
            }));
        }
    }
    void schedule()
    {
        if (cancelled_ || ready_.empty() || flush_.isActive()) return;
        const bool Last = inputDone_ && pending_.empty() && active_ == 0;
        flush_.start(!published_ || Last ? 0 : int(qMax<qint64>(0, interval_ - lastFlush_.elapsed())));
    }
    void publish()
    {
        if (cancelled_ || ready_.empty()) return;
        // Keep the current rows stable through a sequence of arrow keys or wheel events.
        // The producer already stops at its high-water mark while display is deferred.
        if (published_ && lastFlush_.elapsed() < interval_ + 2000 && hc::ui::InputGate::Busy()) {
            flush_.start(hc::ui::InputGate::DefaultQuietMs);
            return;
        }
        // Yield between slices of the same display update to service input.
        if (!displayRemaining_) {
            displayRemaining_ = ready_.size();
            lastFlush_.restart();
        }
        const auto Count = std::min<size_t>(displayRemaining_, 512);
        Entries Items;
        Items.reserve(Count);
        for (size_t Row = 0; Row < Count; ++Row) {
            Items.push_back(std::move(ready_.front()));
            ready_.pop_front();
        }
        published_ += Count;
        if (append_) append_(std::move(Items));
        displayRemaining_ -= Count;
        if (displayRemaining_) flush_.start(0);
        pump(); acknowledge(); schedule(); updateStatus();
    }
    void updateStatus()
    {
        if (!status_ || cancelled_) return;
        const auto Progress = !snapshot_ && !inputDone_ ? tr("Everything 검색 중…") : Running() ? tr("Everything 결과 추가 중…")
            : !failure_.isEmpty() ? tr("Everything 부분 결과") : tr("Everything 검색 완료");
        auto Source = Progress;
        if (native_) Source = !snapshot_ && !inputDone_ ? tr("HC 색인기 검색 중…") : Running() ? tr("HC 색인기 결과 추가 중…")
            : !failure_.isEmpty() ? tr("HC 색인기 검색 중단") : tr("HC 색인기 검색 완료");
        auto Text = (approximate_ ? tr("%1 · 일치 약 %2개 · 표시 %3개") : tr("%1 · 일치 %2개 · 표시 %3개")).arg(Source).arg(total_).arg(published_);
        if (skipped_) Text += tr(" · 파일 확인 실패 %1개").arg(skipped_);
        if (!coverage_.isEmpty()) Text += " · " + coverage_;
        if (!failure_.isEmpty()) Text += " · " + failure_;
        if (Text != lastStatus_) { lastStatus_ = Text; status_(Text); }
    }
    std::shared_ptr<storage::IStorageProvider> local_, smb_;
    index::TagExpression filter_;
    quint32 sourceOffset_ = 0;
    index::SearchRequest next_;
    std::shared_ptr<index::IndexClient::Connection> connection_ = std::make_shared<index::IndexClient::Connection>();
    QString fallbackMatch_;
    bool native_ = false, allowFallback_ = false, fetching_ = false;
    QProcess* process_ = nullptr;
    QTimer flush_, count_;
    QElapsedTimer lastFlush_;
    std::stop_source stop_;
    QByteArray buffer_;
    QString query_, failure_, coverage_, lastStatus_;
    QSet<QString> seen_;
    std::deque<QString> pending_;
    std::deque<quint64> acknowledgements_;
    std::deque<storage::EntrySnapshot> ready_;
    size_t displayRemaining_ = 0;
    quint64 total_ = 0, received_ = 0, published_ = 0, skipped_ = 0, sequence_ = 0;
    qsizetype pendingBytes_ = 0;
    int active_ = 0, interval_ = 500;
    bool snapshot_ = false, ended_ = false, inputDone_ = false, cancelled_ = false, hideInaccessible_ = true, approximate_ = false, probe_ = false;
};
}
