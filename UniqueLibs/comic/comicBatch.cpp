#include "stdafx.h"
#include "comicBatch.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPanes.hpp"
#include "comicProbe.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCollator>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicBatch, "hc.comic.batch")

namespace hc::comic
{
    using namespace storage;
    namespace
    {
        QString Clean(const QString& Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)); }
        // The names above a file, the nearest first. The root of a drive tells nothing.
        QStringList FoldersOf(const QString& Path)
        {
            QStringList Out;
            for (QDir Folder(QFileInfo(Path).absolutePath()); Out.size() < 3 && !Folder.isRoot() && !Folder.dirName().isEmpty();) { Out << Folder.dirName(); if (!Folder.cdUp()) break; }
            return Out;
        }
    }

    QStringList FindBooks(const QStringList& Paths, std::stop_token Stop, const std::function<void(int)>& Found)
    {
        QStringList Out; QSet<QString> Seen;
        const auto Take = [&](const QString& Path, bool Named) {
            if (!MayHoldBook(Path)) return;
            // A file the user chose himself is not questioned.
            if (!Named && !IsComicName(QFileInfo(Path).fileName())) { const auto Probed = ProbeBook(Path); if (Probed.failed_ || !Probed.pages_) return; }
            const auto Name = Clean(Path); if (Seen.contains(Name.toLower())) return;
            Seen.insert(Name.toLower()); Out << Name; if (Found) Found(int(Out.size()));
        };
        for (const auto& Path : Paths) {
            if (Stop.stop_requested()) return Out;
            if (!QFileInfo(Path).isDir()) { Take(Path, true); continue; }
            if (!EachFile(Path, [&](const QString& File) { if (Stop.stop_requested()) return false; Take(File, false); return true; })) return Out;
        }
        return Out;
    }
    QList<WorkFiles> GroupBooks(const QStringList& Paths)
    {
        QHash<QString, QStringList> Beside;
        for (const auto& Path : Paths) { const QFileInfo Info(Path); Beside[Info.absolutePath().toLower()] << Info.completeBaseName(); }
        struct Group { WorkFiles files_; QList<BookName> names_; QString author_; QList<double> numbers_; };
        std::vector<Group> Groups; QMultiHash<QString, int> Known;
        for (const auto& Path : Paths) {
            const QFileInfo Info(Path); const auto Name = ParseComicName(Info.completeBaseName(), FoldersOf(Path), Beside.value(Info.absolutePath().toLower()));
            const auto One = WantedOf({Name}); const auto Id = One.title_.isEmpty() ? QString{} : ComparableTitle(One.title_) + '|' + EditionMarks(One.title_).join(',') + (One.chapters_ ? "|c" : "|v");
            const auto Author = One.authors_.isEmpty() ? QString{} : ComparableTitle(One.authors_.first());
            int At = -1;
            // The same title of another author is another work.
            if (!Id.isEmpty()) for (const int Candidate : Known.values(Id)) if (auto& Other = Groups[std::size_t(Candidate)].author_; Author.isEmpty() || Other.isEmpty() || Other == Author) { At = Candidate; if (Other.isEmpty()) Other = Author; break; }
            if (At < 0) { At = int(Groups.size()); Groups.push_back({}); Groups.back().author_ = Author; if (!Id.isEmpty()) Known.insert(Id, At); }
            auto& Now = Groups[std::size_t(At)]; Now.files_.files_ << Path; Now.names_ << Name; Now.numbers_ << (Name.volume_ ? double(*Name.volume_) : Name.number_.isEmpty() ? 1e9 : Name.number_.toDouble());
        }
        QCollator Order; Order.setNumericMode(true); Order.setCaseSensitivity(Qt::CaseInsensitive);
        QList<WorkFiles> Out;
        for (auto& Now : Groups) {
            QList<int> Places; for (int I = 0; I < Now.files_.files_.size(); ++I) Places << I;
            std::ranges::stable_sort(Places, [&](int A, int B) { return Now.numbers_[A] != Now.numbers_[B] ? Now.numbers_[A] < Now.numbers_[B] : Order.compare(Now.files_.files_[A], Now.files_.files_[B]) < 0; });
            WorkFiles One; for (const int I : std::as_const(Places)) One.files_ << Now.files_.files_[I];
            const auto Files = WantedOf(Now.names_); One.title_ = Files.title_; One.author_ = Files.authors_.join(QStringLiteral(", "));
            Out << std::move(One);
        }
        std::ranges::stable_sort(Out, [&](const WorkFiles& A, const WorkFiles& B) { return A.title_.isEmpty() != B.title_.isEmpty() ? B.title_.isEmpty() : Order.compare(A.title_, B.title_) < 0; });
        return Out;
    }
    QString FormatCounts(const QStringList& Files)
    {
        QMap<QString, int> Counts; for (const auto& Path : Files) ++Counts[QFileInfo(Path).isDir() ? QObject::tr("폴더") : QFileInfo(Path).suffix().toUpper()];
        QStringList Out; for (auto At = Counts.cbegin(); At != Counts.cend(); ++At) Out << QObject::tr("%1 %2개").arg(At.key()).arg(At.value());
        return Out.join(QStringLiteral(", "));
    }

    ComicBatch::ComicBatch(ComicHost* Host, ComicSettings Settings, QObject* Parent) : QObject(Parent), host_(Host), settings_(std::move(Settings))
    {
        next_.setSingleShot(true); next_.setInterval(0); connect(&next_, &QTimer::timeout, this, &ComicBatch::advance);
    }
    ComicBatch::~ComicBatch() { stop_.request_stop(); }
    void ComicBatch::Open(const QStringList& Paths) { source_ = Paths; works_.clear(); emit reset(); Regroup(); }
    void ComicBatch::Regroup()
    {
        stop_.request_stop(); stop_ = {}; const auto Run = ++run_; scanning_ = true; scanned_ = 0; emit scanned(0);
        auto* Watch = new QFutureWatcher<QList<WorkFiles>>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Run] { Watch->deleteLater(); if (Run != run_) return; scanning_ = false; show(Watch->result()); });
        const auto Tell = [Guard = QPointer<ComicBatch>(this), Run](int Count) {
            if (Count % 10 != 1) return;
            QMetaObject::invokeMethod(qApp, [Guard, Run, Count] { if (Guard && Guard->run_ == Run) { Guard->scanned_ = Count; emit Guard->scanned(Count); } }, Qt::QueuedConnection);
        };
        Watch->setFuture(QtConcurrent::run([Paths = source_, Stop = stop_.get_token(), Tell] { return GroupBooks(FindBooks(Paths, Stop, Tell)); }));
    }
    void ComicBatch::show(const QList<WorkFiles>& Found)
    {
        // A work which was accepted keeps its values while its files are the same.
        std::vector<std::unique_ptr<Work>> Before; Before.swap(works_);
        for (const auto& Files : Found) {
            const auto Same = std::ranges::find_if(Before, [&](const auto& One) { return One && One->files_.files_ == Files.files_ && (One->confirmed_ || One->files_ == Files); });
            if (Same != Before.end()) works_.push_back(std::move(*Same)); else add(Files);
        }
        scanned_ = Files(); emit reset(); next_.start();
    }
    void ComicBatch::add(WorkFiles Files)
    {
        auto One = std::make_unique<Work>(); One->files_ = std::move(Files); One->session_ = std::make_shared<ComicSession>(host_, settings_);
        One->finder_ = new ComicFinder(One->session_.get(), host_ ? host_->Lookup() : nullptr);
        connect(One->finder_, &ComicFinder::changed, this, [this, Raw = One.get()] {
            const auto Found = std::ranges::find_if(works_, [&](const auto& Item) { return Item.get() == Raw; }); if (Found == works_.end()) return;
            settle(*Raw); emit changed(int(Found - works_.begin())); next_.start();
        });
        connect(One->finder_, &ComicFinder::browserRequested, this, [this, Raw = One.get()](const QString& Query, const QUrl& Page, bool Direct) {
            const auto Found = std::ranges::find_if(works_, [&](const auto& Item) { return Item.get() == Raw; }); if (Found != works_.end()) emit browserRequested(int(Found - works_.begin()), Query, Page, Direct);
        });
        works_.push_back(std::move(One));
    }
    // Two works at a time: one waits for a service while the files of the next are read.
    void ComicBatch::advance()
    {
        int Busy = 0;
        for (const auto& One : works_) Busy += One->started_ && (One->session_->Reading() || One->finder_->Now() == ComicFinder::State::Searching);
        for (std::size_t I = 0; I < works_.size() && Busy < 2; ++I) {
            auto& One = *works_[I]; if (One.started_) continue;
            One.started_ = true; ++Busy; One.session_->Select(One.files_.files_); emit changed(int(I));
        }
    }
    void ComicBatch::settle(Work& One)
    {
        if (!One.started_ || One.session_->Reading() || One.settled_) return;
        // The site is opened by the user, never by the program for one work after the other.
        if (One.finder_->OneWork() && !One.finder_->Wanted().title_.isEmpty()) One.finder_->SearchOnce(true);
        if (One.finder_->Now() == ComicFinder::State::Searching) return;
        One.settled_ = true;
        if (One.finder_->Now() == ComicFinder::State::Found && One.finder_->Chosen() >= 0 && !One.finder_->Undecided()) One.picked_ = true;
    }
    int ComicBatch::Files() const { int Out = 0; for (const auto& One : works_) Out += int(One->files_.files_.size()); return Out; }

    ComicBatch::Verdict ComicBatch::Of(int Index) const
    {
        const auto& One = At(Index); const auto Now = One.finder_->Now();
        if (One.saved_) return Verdict::Certain;
        if (!One.started_ || One.session_->Reading() || Now == ComicFinder::State::Searching) return Verdict::Waiting;
        const auto* Work = One.finder_->Work(); if (!Work) return Verdict::Check;
        return One.confirmed_ || Work->score_ >= settings_.certain_ ? Verdict::Certain : Verdict::Check;
    }
    QString ComicBatch::State(int Index) const
    {
        using Is = ComicFinder::State;
        const auto& One = At(Index);
        if (One.saved_) return tr("저장됨");
        if (!One.started_) return tr("기다리는 중");
        if (One.session_->Reading()) return tr("파일을 읽는 중…");
        if (!One.finder_->OneWork()) return tr("이름 확인 필요");
        switch (One.finder_->Now()) {
        case Is::Searching: return tr("찾는 중…");
        case Is::Nothing: return tr("결과 없음");
        case Is::NoKey: return tr("키가 없어 찾지 못함");
        case Is::Failed: return tr("찾지 못함");
        case Is::Pick: return tr("리디북스에서 고르기");
        case Is::Check: return tr("사람 확인 필요");
        case Is::Linked: return tr("이미 연결됨");
        case Is::Idle: return tr("정보가 이미 있음");
        case Is::Found: break;
        }
        const auto* Work = One.finder_->Work();
        if (!Work) { const auto Alike = AlikeCount(One.finder_->Works()); return Alike > 1 ? tr("후보 %1개가 비슷함").arg(Alike) : tr("후보 %1개").arg(One.finder_->Works().size()); }
        if (One.confirmed_) return tr("확정 %1%").arg(Work->score_);
        return Work->score_ >= settings_.certain_ ? tr("확실 %1%").arg(Work->score_) : tr("일치율 %1%").arg(Work->score_);
    }
    QString ComicBatch::Detail(int Index) const
    {
        const auto& One = At(Index); QStringList Out;
        if (One.files_.title_.isEmpty()) Out << tr("제목을 찾지 못함"); else Out << (One.files_.author_.isEmpty() ? tr("작가 모름") : One.files_.author_);
        auto Files = One.finder_->Wanted(); Files.title_.clear();
        if (const auto Range = FilesText(Files, false).trimmed(); !Range.isEmpty() && !One.files_.title_.isEmpty()) Out << Range;
        Out << FormatCounts(One.files_.files_);
        return Out.join(QStringLiteral(" · "));
    }
    void ComicBatch::Pick(int Index, bool On)
    {
        auto& One = *works_[std::size_t(Index)]; if (On && !One.finder_->Work()) return;
        if (On && Of(Index) != Verdict::Certain) One.confirmed_ = true;
        One.picked_ = On; if (On) One.saved_ = false; emit changed(Index);
    }
    bool ComicBatch::Confirm(int Index)
    {
        auto& One = *works_[std::size_t(Index)];
        if (!One.finder_->Work()) { if (One.finder_->Works().isEmpty()) return false; One.finder_->Choose(0); }
        One.confirmed_ = One.picked_ = One.settled_ = true; One.saved_ = false; emit changed(Index); return true;
    }
    void ComicBatch::Rename(int Index, const QString& Title, const QString& Author)
    {
        auto& One = *works_[std::size_t(Index)]; const auto Authors = SplitNames(Author);
        One.files_.title_ = Title.trimmed(); One.files_.author_ = Authors.join(QStringLiteral(", ")); One.confirmed_ = One.picked_ = One.settled_ = One.saved_ = false;
        One.session_->Rename(One.files_.files_, One.files_.title_, Authors); emit changed(Index);
    }
    QList<int> ComicBatch::Picked() const
    {
        QList<int> Out; for (int I = 0; I < Count(); ++I) if (At(I).picked_ && At(I).finder_->Work()) Out << I;
        return Out;
    }
    void ComicBatch::Adjust(const std::function<void(ComicSettings&)>& Change)
    {
        Change(settings_);
        for (const auto& One : works_) {
            One->session_->Adjust(settings_); if (!One->finder_->Work()) continue;
            // Values of the last way of saving are taken back first.
            One->session_->Hold(true); for (const auto& Path : One->files_.files_) { One->session_->ForgetFound(Path); if (!settings_.cover_) One->session_->SetCover(Path, {}); } One->session_->Hold(false);
            One->finder_->Fill();
        }
    }
    void ComicBatch::Saved(const QList<SaveRow>& Rows)
    {
        for (int I = 0; I < Count(); ++I) {
            auto& One = *works_[std::size_t(I)]; int Done = 0, Rest = 0;
            for (const auto& Row : Rows) if (Row.session_ == One.session_) ++(Row.state_ == SaveRow::State::Done ? Done : Rest);
            if (!Done && !Rest) continue;
            One.saved_ = Done && !Rest; One.picked_ = !One.saved_ && One.finder_->Work(); emit changed(I);
        }
    }
    void ComicBatch::Retry()
    {
        for (int I = 0; I < Count(); ++I) {
            auto& One = *works_[std::size_t(I)]; const auto Now = One.finder_->Now();
            if (!One.started_ || One.session_->Reading() || (Now != ComicFinder::State::NoKey && Now != ComicFinder::State::Failed && Now != ComicFinder::State::Idle)) continue;
            One.settled_ = false; settle(One); emit changed(I);
        }
    }
    int ComicBatch::Unsaved() const { return int(std::ranges::count_if(works_, [](const auto& One) { return One->confirmed_ && !One->saved_ && !One->session_->Pending().isEmpty(); })); }
    int ComicBatch::Loading() const
    {
        int Out = 0; for (const int I : Picked()) Out += At(I).finder_->Loading();
        return Out;
    }

    QString WhatText(SaveRow::What What)
    {
        switch (What) {
        case SaveRow::What::New: return QObject::tr("새로 넣기");
        case SaveRow::What::Fill: return QObject::tr("빈 항목 채우기");
        case SaveRow::What::Replace: return QObject::tr("값 바꾸기");
        case SaveRow::What::Convert: return QObject::tr("CBZ로 바꿔서 넣기");
        case SaveRow::What::Beside: return QObject::tr("XML만 따로 저장");
        case SaveRow::What::Skip: break;
        }
        return QObject::tr("건너뜀");
    }
    QString StateText(const SaveRow& Row)
    {
        switch (Row.state_) {
        case SaveRow::State::Waiting: return QObject::tr("대기 중");
        case SaveRow::State::Saving: return Row.what_ == SaveRow::What::Convert ? QObject::tr("CBZ로 바꾸는 중") : Row.what_ == SaveRow::What::Beside ? QObject::tr("저장하는 중") : QObject::tr("압축 재작성");
        // The first sentence says why. The window says once that these files did not change.
        case SaveRow::State::Failed: return Row.error_ ? ErrorLine(*Row.error_).section(QStringLiteral(". "), 0, 0) : QObject::tr("저장하지 못함");
        case SaveRow::State::Passed: return QObject::tr("결과 확인 중");
        case SaveRow::State::Undone: return QObject::tr("되돌림");
        case SaveRow::State::Done: break;
        }
        if (Row.what_ == SaveRow::What::Convert) return QObject::tr("%1에서 바꿈 · 원본 유지").arg(QFileInfo(Row.path_).suffix().toUpper());
        return Row.what_ == SaveRow::What::Beside ? QObject::tr("XML로 따로 저장됨 · %1개 항목").arg(Row.count_) : QObject::tr("저장됨 · %1개 항목").arg(Row.count_);
    }
    QList<SaveRow> PlanRows(const ComicBatch& Batch)
    {
        QList<SaveRow> Out; const auto& Settings = Batch.Settings();
        for (const int I : Batch.Picked()) {
            const auto& One = Batch.At(I);
            for (const auto& Path : One.files_.files_) {
                SaveRow Row; Row.session_ = One.session_; Row.path_ = Path; const auto* Book = One.session_->Item(Path);
                if (!Book || !Book->Ready()) { Row.reason_ = Book && Book->error_ ? ErrorLine(*Book->error_) : QObject::tr("읽지 못함"); Out << Row; continue; }
                Row.count_ = Book->ChangeCount(); const bool Known = Book->book_.HasInfo() || !Book->book_.sidecar_.isEmpty(), Rar = Book->book_.kind_ == BookKind::Rar;
                if (Book->Damaged()) Row.reason_ = QObject::tr("XML 오류");
                else if (!Row.count_) Row.reason_ = QObject::tr("바뀐 값 없음");
                else if (Known && Settings.existing_ == ComicSettings::Existing::Skip) Row.reason_ = QObject::tr("이미 정보가 있음");
                else if (Rar) Row.what_ = One.session_->Converts(*Book) ? SaveRow::What::Convert : SaveRow::What::Beside;
                else if (!Known) Row.what_ = SaveRow::What::New;
                else Row.what_ = std::ranges::all_of(Book->Changed(), [&](Field Element) { return Book->base_.Value(Element).isEmpty(); }) ? SaveRow::What::Fill : SaveRow::What::Replace;
                Row.picked_ = Row.what_ != SaveRow::What::Skip;
                if (Row.picked_ && Row.what_ != SaveRow::What::Beside && Book->book_.kind_ != BookKind::Folder) Row.size_ = Book->book_.revision_.size_ + (Book->cover_ ? Book->cover_->bytes_.size() : 0);
                Out << Row;
            }
        }
        return Out;
    }
    qint64 NeededSpace(const QList<SaveRow>& Rows)
    {
        // A RAR file is unpacked before its CBZ is built.
        qint64 Out = 0; for (const auto& Row : Rows) if (Row.Wanted()) Out = qMax(Out, Row.what_ == SaveRow::What::Convert ? Row.size_ * 2 : Row.size_);
        return Out;
    }

    ComicSaveRun::ComicSaveRun(ComicHost* Host, QList<SaveRow> Rows, int KeepDays, QObject* Parent) : QObject(Parent), host_(Host), keepDays_(KeepDays)
    {
        for (auto& Row : Rows) if (Row.Wanted()) { Row.state_ = SaveRow::State::Waiting; Row.error_.reset(); rows_ << std::move(Row); }
        watch_.setInterval(150); connect(&watch_, &QTimer::timeout, this, &ComicSaveRun::poll);
    }
    int ComicSaveRun::Done() const { return int(std::ranges::count(rows_, SaveRow::State::Done, &SaveRow::state_)); }
    int ComicSaveRun::Failed() const { return int(std::ranges::count(rows_, SaveRow::State::Failed, &SaveRow::state_)); }
    int ComicSaveRun::Left() const { return int(std::ranges::count(rows_, SaveRow::State::Waiting, &SaveRow::state_)); }
    bool ComicSaveRun::CanUndo() const { return !Running() && !runs_.isEmpty() && Done(); }
    bool ComicSaveRun::Start()
    {
        if (Running() || !host_) return false;
        SaveRequest Request; Request.history_ = host_->History(); Request.keepDays_ = keepDays_; order_.clear(); QStringList Names; total_ = bytes_ = failed_ = 0; position_ = passed_ = 0; current_.clear();
        for (int I = 0; I < rows_.size(); ++I) {
            auto& Row = rows_[I]; if (Row.state_ != SaveRow::State::Waiting && Row.state_ != SaveRow::State::Failed) continue;
            auto Edit = Row.session_->EditOf(Row.path_); if (!Edit) { Row.state_ = SaveRow::State::Failed; Row.error_ = Error{ErrorCategory::StaleRevision, "comic-book-changed", {"comic"}}; continue; }
            Row.state_ = SaveRow::State::Waiting; Row.error_.reset(); order_ << I; Names << Edit->path_; total_ += std::uint64_t(qMax<qint64>(0, Row.size_)); Request.edits_ << std::move(*Edit);
        }
        if (Request.edits_.isEmpty()) { emit changed(); return false; }
        OperationContext Context; host_->Prepare(Context); const auto Run = Request.run_;
        const auto Refuse = [&](const Error& Reason) { for (const int I : std::as_const(order_)) { rows_[I].state_ = SaveRow::State::Failed; rows_[I].error_ = Reason; } order_.clear(); emit changed(); emit finished(); return false; };
        auto Job = PrepareComicSave(std::move(Request), std::move(Context)); if (!Job.HasValue()) return Refuse(Job.Failure());
        const auto Handle = host_->Submit(std::move(Job.Value()), tr("만화 정보 저장 · %1개").arg(Names.size()), Names, [Guard = QPointer<ComicSaveRun>(this)](const operations::JobResult& Result) { if (Guard) Guard->finish(Result); }, true);
        if (!Handle.HasValue()) return Refuse(Handle.Failure());
        job_ = Handle.Value(); undoing_ = false; runs_.prepend(Run); watch_.start();
        QHash<ComicSession*, QStringList> Shared; for (const int I : std::as_const(order_)) Shared[rows_[I].session_.get()] << rows_[I].path_;
        for (auto At = Shared.cbegin(); At != Shared.cend(); ++At) At.key()->Lend(At.value(), job_);
        emit changed(); return true;
    }
    void ComicSaveRun::Stop() { if (Running() && host_) host_->Cancel(job_); }
    void ComicSaveRun::poll()
    {
        const auto Now = host_->Snapshot(job_); if (!Now) return;
        current_ = QString::fromStdString(Now->progress_.currentItem_); position_ = qMin(int(Now->progress_.itemsDone_.value_or(0)), int(order_.size()) - 1); bytes_ = Now->progress_.bytesDone_;
        // The files are saved in this order, and the job counts the failures. With several files since the last look it does not tell which one failed.
        if (!undoing_ && position_ >= passed_) {
            const auto Bad = Now->failedItems_ - failed_; const auto Over = !Bad ? SaveRow::State::Done : Bad == std::uint64_t(position_ - passed_) ? SaveRow::State::Failed : SaveRow::State::Passed;
            for (int I = passed_; I < position_; ++I) rows_[order_[I]].state_ = Over;
            rows_[order_[position_]].state_ = SaveRow::State::Saving; passed_ = position_; failed_ = Now->failedItems_;
        }
        emit changed();
    }
    void ComicSaveRun::finish(const operations::JobResult& Result)
    {
        watch_.stop(); job_.clear();
        QHash<QString, const operations::ItemOutcome*> Outcomes; for (const auto& Outcome : Result.items_) Outcomes.insert(Clean(QString::fromStdString(Outcome.item_)).toLower(), &Outcome);
        QHash<ComicSession*, QStringList> Shared; const bool Stopped = Result.snapshot_.state_ == operations::JobState::Cancelled;
        for (const int I : std::as_const(order_)) {
            auto& Row = rows_[I]; const auto* Outcome = Outcomes.value(Clean(Row.path_).toLower()); Shared[Row.session_.get()] << Row.path_;
            if (Outcome && Outcome->status_ == operations::ItemOutcome::Status::Completed) { Row.state_ = SaveRow::State::Done; continue; }
            // A stop leaves the rest as it was: it can be saved later.
            Row.state_ = !Outcome && Stopped ? SaveRow::State::Waiting : SaveRow::State::Failed;
            Row.error_ = Outcome && Outcome->error_ ? Outcome->error_ : Row.state_ == SaveRow::State::Failed ? Result.snapshot_.error_ : std::nullopt;
        }
        for (auto At = Shared.cbegin(); At != Shared.cend(); ++At) At.key()->Settle(At.value(), Result);
        order_.clear(); emit changed(); emit finished();
    }
    bool ComicSaveRun::Undo()
    {
        if (!CanUndo() || !host_) return false;
        // One job for each save, the last one first.
        OperationContext Context; host_->Prepare(Context); UndoRequest Request; Request.history_ = host_->History(); Request.run_ = runs_.front();
        auto Job = PrepareComicUndo(std::move(Request), std::move(Context));
        if (!Job.HasValue()) { qCWarning(lcComicBatch) << "undo" << Job.Failure().code_.c_str(); runs_.removeFirst(); if (CanUndo()) return Undo(); emit finished(); return false; }
        QStringList Names; order_.clear(); for (int I = 0; I < rows_.size(); ++I) if (rows_[I].state_ == SaveRow::State::Done) { Names << rows_[I].path_; order_ << I; }
        const auto Handle = host_->Submit(std::move(Job.Value()), tr("만화 정보 되돌리기 · %1개").arg(Names.size()), Names, [Guard = QPointer<ComicSaveRun>(this)](const operations::JobResult& Result) { if (Guard) Guard->undone(Result); }, true);
        if (!Handle.HasValue()) { order_.clear(); emit finished(); return false; }
        job_ = Handle.Value(); undoing_ = true; bytes_ = position_ = 0; watch_.start(); emit changed(); return true;
    }
    void ComicSaveRun::undone(const operations::JobResult& Result)
    {
        watch_.stop(); job_.clear(); order_.clear(); runs_.removeFirst();
        for (const auto& Outcome : Result.items_)
            for (auto& Row : rows_) {
                const auto Name = Clean(QString::fromStdString(Outcome.item_)); if (Clean(Row.path_).compare(Name, Qt::CaseInsensitive)) continue;
                if (Outcome.status_ == operations::ItemOutcome::Status::Completed) { Row.state_ = SaveRow::State::Undone; Row.error_.reset(); }
                else Row.error_ = Outcome.error_;
                Row.session_->Reload(Row.path_);
            }
        if (CanUndo() && Result.snapshot_.state_ != operations::JobState::Cancelled) { Undo(); return; }
        undoing_ = false; emit changed(); emit finished();
    }
}
