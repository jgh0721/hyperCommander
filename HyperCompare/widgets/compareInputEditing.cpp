#include "stdafx.h"
#include "compareWindow.hpp"
#include "remoteCompareSave.hpp"
#include "runtime/binarySession.hpp"
#include <QPointer>
#include "runtime/compareStorage.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/document/remoteSaveIssues.hpp"
#include <QFileDialog>
#include <QTemporaryDir>
#include <QSaveFile>
#include "comparePalette.hpp"
#include "largeTextView.hpp"
#include "boundedEditor.hpp"
#include "chunkGutter.hpp"
#include "mergeController.hpp"
#include "scrollSynchronizer.hpp"
#include "multiPaneAlignment.hpp"
#include "overviewBar.hpp"
#include "semanticView.hpp"
#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>
#include <QJsonDocument>
#include <QtConcurrentRun>
#include <ScintillaEditBase.h>

namespace hc::compare
{
    static QString remoteChangedMessage(const QString &Path)
    {
        return Path.startsWith("hc:", Qt::CaseInsensitive) ? QObject::tr("그사이 다른 PC의 파일이 바뀌었습니다")
            : QObject::tr("그사이 서버의 파일이 바뀌었습니다");
    }

    void ReviewRemoteSave(QWidget *Owner, QLabel *Status, const Snapshot &Source, QString Error,
        SaveEditedDocument Save, std::function<void(const Snapshot &)> Installed)
    {
        Error = Error.section('\n', 0, 0);
        const bool Changed = Error == "InputChangedBeforeSave" || Error == "save.changed" || Error == "stream.stale";
        Status->setText(Changed ? remoteChangedMessage(Source.path_) : CompareRemoteError(Error));
        auto *Read = new QFutureWatcher<std::optional<Snapshot>>(Owner);
        QObject::connect(Read, &QFutureWatcherBase::finished, Owner, [=, Guard = QPointer<QWidget>(Owner)] {
            auto Current = Read->result();
            Read->deleteLater();
            document::RemoteDocument Doc;
            Doc.path_ = Source.path_;
            Doc.entry_ = Source.entry_;
            Doc.name_ = CompareConnectionName(Doc.path_);
            Doc.display_ = CompareDisplay(Doc.path_).mid(Doc.name_.size() + 1);
            for (auto Profile : CompareProfiles()["items"].toArray())
                if (Profile.toObject()["id"] == Doc.path_.section('/', 2, 2)) Doc.user_ = Profile.toObject()["user"].toString();
            using Category = storage::ErrorCategory;
            const auto Kind = Changed ? Category::StaleRevision : Error == "save.denied" || Error == "file.denied" ?
                Category::AccessDenied : Category::Unavailable;
            document::SaveIssue(Owner, Doc, {Kind, Error.toStdString()}, Current ? std::optional(Current->entry_) : std::nullopt,
                bool(Current), [=](document::RemoteChoice Choice) {
                    using Action = document::RemoteChoice;
                    if (!Guard || Choice == Action::Cancel) return;
                    Snapshot Target = Source;
                    std::shared_ptr<QTemporaryDir> Temp;
                    if (Choice == Action::Replace) {
                        if (!Current) return;
                        Target.entry_ = Current->entry_;
                        Target.streamedHash_ = Current->RawHash();
                    } else {
                        Target.exists_ = false;
                        Target.entry_ = {};
                        Target.streamedHash_.clear();
                        if (Choice == Action::Compare) {
                            Temp = std::make_shared<QTemporaryDir>();
                            if (!Temp->isValid()) { Status->setText(QObject::tr("임시 폴더를 만들 수 없습니다.")); return; }
                            Target.path_ = Temp->filePath("edited-" + Doc.display_.section('/', -1));
                        } else if (Choice == Action::Local) {
                            Target.path_ = QFileDialog::getSaveFileName(Owner, QObject::tr("이 PC에 저장"));
                            if (Target.path_.isEmpty()) return;
                        } else if (Choice == Action::Rename) {
                            bool Ok = false;
                            const auto Name = hc::ui::InputDialog::getText(Owner, QObject::tr("다른 이름으로 저장"),
                                QObject::tr("새 파일 이름"), QLineEdit::Normal, Doc.display_.section('/', -1), &Ok);
                            if (!Ok) return;
                            auto Raw = remote::NameBytes(Name, CompareCharset(Source.path_));
                            auto Parent = remote::Parent(CompareLocation(Source.path_));
                            auto Other = Raw && Parent ? remote::Child(*Parent, *Raw) : std::nullopt;
                            if (!Other || CompareKey(remote::Uri(*Other)) == CompareKey(Source.path_)) {
                                Status->setText(QObject::tr("이 폴더에 쓸 수 있는 다른 파일 이름을 입력하세요."));
                                return;
                            }
                            Target.path_ = remote::Uri(*Other);
                        } else return;
                    }
                    if (!Guard) return;
                    using Reply = QPair<Snapshot, QString>;
                    auto *Write = new QFutureWatcher<Reply>(Owner);
                    QObject::connect(Write, &QFutureWatcherBase::finished, Owner, [=] {
                        const auto Result = Write->result();
                        Write->deleteLater();
                        if (!Result.second.isEmpty()) { Status->setText(CompareRemoteError(Result.second)); return; }
                        if (Temp) {
                            Request Pair;
                            Pair.file1_ = Target.path_;
                            Pair.file2_ = Source.path_;
                            Pair.resourceLifetime_ = Temp;
                            auto *Window = new CompareWindow(Pair);
                            Window->setAttribute(Qt::WA_DeleteOnClose);
                            Window->show();
                        } else if (Choice == Action::Replace) Installed(Result.first);
                        else Status->setText(QObject::tr("사본을 저장했습니다."));
                    });
                    Write->setFuture(QtConcurrent::run([Save, Target] {
                        try { return Reply{Save(Target, Budget{}), QString{}}; }
                        catch (const std::exception &Failure) { return Reply{Snapshot{}, QString::fromUtf8(Failure.what())}; }
                    }));
                });
        });
        Read->setFuture(QtConcurrent::run([Source, Changed]() -> std::optional<Snapshot> {
            if (Changed) try { return OpenBinary(Source.path_, {}).original_; }
            catch (const std::exception &) {}
            return {};
        }));
    }

    namespace
    {
        // Save a separate sibling without changing the open buffer or its overwrite baseline.
        void saveRemoteCopy(QWidget *Owner, QLabel *Status, Snapshot Source, QByteArray Text)
        {
            bool Accepted = false;
            const auto Name = hc::ui::InputDialog::getText(Owner, QObject::tr("다른 이름으로 저장"), QObject::tr("새 파일 이름"),
                QLineEdit::Normal, CompareDisplay(Source.path_).section('/', -1), &Accepted);
            if (!Accepted) return;
            const auto At = remote::Parse(Source.path_, CompareCharset(Source.path_));
            const auto Parent = At ? remote::Parent(*At) : std::nullopt;
            const auto Encoded = remote::NameBytes(Name, CompareCharset(Source.path_));
            const auto Child = Parent && Encoded ? remote::Child(*Parent, *Encoded) : std::nullopt;
            if (!Child || CompareKey(remote::Uri(*Child)) == CompareKey(Source.path_)) {
                Status->setText(QObject::tr("이 폴더에 쓸 수 있는 다른 파일 이름을 입력하세요."));
                return;
            }
            Source.path_ = remote::Uri(*Child);
            Source.exists_ = false;
            Source.entry_ = {};
            auto *Watcher = new QFutureWatcher<InputSaveResult>(Owner);
            const auto Peer = Source.path_.startsWith("hc:", Qt::CaseInsensitive);
            QObject::connect(Watcher, &QFutureWatcherBase::finished, Owner, [Watcher, Status, Peer] {
                const auto Saved = Watcher->result();
                Watcher->deleteLater();
                Status->setText(Saved.error_.isEmpty() ? (Peer ? QObject::tr("다른 PC에 사본을 저장했습니다.") : QObject::tr("서버에 사본을 저장했습니다.")) : CompareRemoteError(Saved.error_));
            });
            Status->setText(Peer ? QObject::tr("다른 PC에 사본을 저장하는 중…") : QObject::tr("서버에 사본을 저장하는 중…"));
            Watcher->setFuture(QtConcurrent::run([Source = std::move(Source), Text = std::move(Text)] {
                Budget Limits;
                Limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
                return SaveInputBuffer(Source, Text, Limits);
            }));
        }

        QByteArray bytes(ScintillaEditBase* Editor)
        {
            QByteArray value(qsizetype(Editor->send(SCI_GETLENGTH)) + 1, '\0');
            Editor->send(SCI_GETTEXT, uptr_t(value.size()), reinterpret_cast<sptr_t>(value.data())); value.chop(1); return value;
        }
    }
    void CompareWindow::setupInputEditing()
    {
        bufferTimer_.setSingleShot(true); bufferTimer_.setInterval(120);
        connect(&bufferTimer_, &QTimer::timeout, this, &CompareWindow::compareInputBuffers);
        auto* menu = menuBar()->actions().front()->menu(); menu->addSeparator();
        for (int i = 0; i < 3; ++i)
        {
            auto* action = menu->addAction(tr("FILE %1 저장").arg(i + 1), this, [this, i] { saveInput(i); });
            action->setObjectName(QString("saveInput%1").arg(i + 1)); action->setVisible(false); inputSaveActions_.push_back(action);
        }
        connect(&bufferWatcher_, &QFutureWatcher<BufferComparison>::finished, this, [this] {
            const auto computed = bufferWatcher_.result();
            if (!sourceEditing_) return;
            if (computed.generation_ != bufferGeneration_) { bufferTimer_.start(); return; }
            sourcePending_ = false; sourceValid_ = computed.result_.completion_ == "Complete"; inputError_ = computed.result_.error_;
            if (sourceValid_)
            {
                // Only working-text metadata is replaced; disk revisions/encoding
                // remain the independently saved snapshots for each input.
                for (int i = 0; i < result_.inputs_.size(); ++i) result_.inputs_[i].utf8_ = computed.result_.inputs_[i].utf8_;
                changedInputs_.fill(false);
                result_.pairViews_ = computed.result_.pairViews_; result_.edits_ = computed.result_.edits_;
                result_.semantic_ = computed.result_.semantic_; result_.textComparison_ = computed.result_.textComparison_;
                result_.outcome_ = computed.result_.outcome_; result_.exitCode_ = computed.result_.exitCode_;
                result_.comparisons_ = computed.result_.comparisons_;
                QVector<std::pair<sptr_t, sptr_t>> views;
                for (auto* editor : editors_) views.push_back({editor->send(SCI_DOCLINEFROMVISIBLE, editor->send(SCI_GETFIRSTVISIBLELINE)), editor->send(SCI_GETXOFFSET)});
                semantic_->SetResult(result_.semantic_, !request_.base_.isEmpty()); details_->setTabVisible(1, !result_.semantic_["pairs"].toArray().isEmpty());
                applyFunctionMarks();
                applyPairView(); rebuildMultiAlignment(); applyAppearance();
                if (scroll_) scroll_->SetEnabled(false);
                for (int i = 0; i < editors_.size(); ++i)
                {
                    editors_[i]->send(SCI_SETFIRSTVISIBLELINE, std::max<sptr_t>(0, editors_[i]->send(SCI_VISIBLEFROMDOCLINE, views[i].first)));
                    editors_[i]->send(SCI_SETXOFFSET, views[i].second);
                }
            }
            updateMerge();
        });
        connect(&inputSaveWatcher_, &QFutureWatcher<InputSaveResult>::finished, this, [this] {
            const auto saved = inputSaveWatcher_.result(); const auto side = savingInput_; savingInput_ = -1;
            for (int i = 0; i < editors_.size(); ++i) editors_[i]->send(SCI_SETREADONLY, i == 2 && !request_.base_.isEmpty());
            if (saved.error_.isEmpty())
            {
                result_.inputs_[side] = saved.snapshot_; editors_[side]->send(SCI_SETSAVEPOINT);
                inputError_.clear(); invalidateInputComparison();
            }
            else if (RemotePath(saved.snapshot_.path_)) inputSaveError_ =
                saved.error_ == "save.changed" ? remoteChangedMessage(saved.snapshot_.path_) :
                saved.error_ == "save.denied" ? tr("이 파일을 저장할 권한이 없습니다") : CompareRemoteError(saved.error_);
            else inputSaveError_ = tr("FILE %1 저장 실패: %2").arg(side + 1).arg(saved.error_);
            updateMerge();
            state_->setToolTip(QString::fromUtf8(QJsonDocument(QJsonObject{{"error", saved.error_}, {"committed", saved.committed_}, {"warnings", saved.warnings_}, {"recovery", saved.recovery_}}).toJson()));
            if (saved.error_.isEmpty() && (!saved.warnings_.isEmpty() || !saved.recovery_.isEmpty())) state_->setText(tr("저장 완료 — 복구 기록·임시 파일 정리 확인 필요"));
            if (!closing_ && !saved.committed_ && RemotePath(saved.snapshot_.path_) && !saved.error_.isEmpty()) {
                const auto &Source = saved.snapshot_;
                document::RemoteDocument Doc;
                Doc.path_ = Source.path_;
                Doc.entry_ = Source.entry_;
                Doc.name_ = CompareConnectionName(Doc.path_);
                Doc.display_ = CompareDisplay(Doc.path_).mid(Doc.name_.size() + 1);
                for (auto Profile : CompareProfiles()["items"].toArray())
                    if (Profile.toObject()["id"] == Doc.path_.section('/', 2, 2))
                        Doc.user_ = Profile.toObject()["user"].toString();
                const auto Category = saved.error_ == "save.changed" ? storage::ErrorCategory::StaleRevision :
                    saved.error_ == "save.denied" ? storage::ErrorCategory::AccessDenied : storage::ErrorCategory::Unavailable;
                document::SaveIssue(this, Doc, {Category, saved.error_.toStdString()},
                    saved.current_ ? std::optional(saved.current_->entry_) : std::nullopt, true,
                    [this, side, saved](document::RemoteChoice Choice) {
                        using ChoiceType = document::RemoteChoice;
                        if (Choice == ChoiceType::Cancel || busy() || side >= result_.inputs_.size() ||
                            result_.inputs_[side].path_ != saved.snapshot_.path_) return;
                        if (Choice == ChoiceType::Replace && saved.current_) {
                            result_.inputs_[side] = *saved.current_;
                            saveInput(side);
                            return;
                        }
                        if (Choice == ChoiceType::Rename) {
                            saveRemoteCopy(this, state_, saved.snapshot_, bytes(editors_[side]));
                            return;
                        }
                        auto Data = document::EncodeDocumentText(QString::fromUtf8(bytes(editors_[side])),
                            saved.snapshot_.encoding_, saved.snapshot_.bom_);
                        if (!Data.HasValue()) { state_->setText(tr("문자 인코딩을 확인하세요.")); return; }
                        const bool Merge = Choice == ChoiceType::Compare;
                        auto Folder = Merge ? std::make_shared<QTemporaryDir>() : nullptr;
                        if (Folder && !Folder->isValid()) { state_->setText(tr("임시 폴더를 만들 수 없습니다.")); return; }
                        const auto Path = Merge ? Folder->filePath("edited.txt") : QFileDialog::getSaveFileName(this, tr("다른 이름으로 저장"));
                        if (Path.isEmpty()) return;
                        QSaveFile File(Path);
                        if (!File.open(QIODevice::WriteOnly) || File.write(Data.Value()) != Data.Value().size() || !File.commit()) {
                            state_->setText(tr("이 PC에 저장하지 못했습니다.")); return;
                        }
                        if (!Merge) { state_->setText(tr("이 PC에 사본을 저장했습니다.")); return; }
                        Request Next;
                        Next.file1_ = Path;
                        Next.file2_ = saved.snapshot_.path_;
                        Next.resourceLifetime_ = Folder;
                        auto *Window = new CompareWindow(Next);
                        Window->setAttribute(Qt::WA_DeleteOnClose);
                        Window->show();
                    });
            }
            if (closing_) close();
        });
    }
    void CompareWindow::bindInputEditors()
    {
        changedInputs_.fill(false);
        sourceEditing_ = std::none_of(result_.inputs_.cbegin(), result_.inputs_.cend(), [](const auto &Item) { return Item.entry_.locator_.kind_ == storage::LocatorKind::Archive; }) && !request_.readOnlyInputs_ && !merge_ && result_.extension_.isEmpty() && !result_.operation_.startsWith("directory") && result_.inputs_.size() >= 2;
        sourcePending_ = false; sourceValid_ = true; activeInput_ = 0; inputError_.clear(); inputSaveError_.clear(); ++bufferGeneration_;
        if (!sourceEditing_) return;
        for (int i = 0; i < editors_.size(); ++i)
        {
            auto* editor = editors_[i]; editor->send(SCI_SETREADONLY, i == 2 && !request_.base_.isEmpty());
            connect(editor, &ScintillaEditBase::focusChanged, this, [this, i](bool Focused) {
                if (Focused && sourceEditing_) { activeInput_ = i; updateMerge(); }
            });
            connect(editor, &ScintillaEditBase::modified, this, [this, i](Scintilla::ModificationFlags Flags) {
                if (!sourceEditing_) return;
                if (int(Flags) & (SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE))
                {
                    if (scroll_) { scroll_->SetEnabled(false); scroll_->ClearPadding(); }
                }
                if (int(Flags) & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) { changedInputs_[i] = true; invalidateInputComparison(); }
            });
            connect(editor, &ScintillaEditBase::updateUi, this, [this] { if (sourceEditing_) updateInputState(); });
        }
    }
    void CompareWindow::invalidateInputComparison()
    {
        ++bufferGeneration_; if (bufferCanceled_) bufferCanceled_->store(true);
        const bool AlreadyPending = sourcePending_;
        sourcePending_ = true; inputError_.clear(); inputSaveError_.clear();
        if (scroll_) { scroll_->SetEnabled(false); scroll_->ClearPadding(); }
        // Keep the previous raster while the edited buffers are being compared.
        overview_->setEnabled(false);
        if (AlreadyPending) { bufferTimer_.start(); updateInputState(); return; }
        for (auto* editor : editors_)
        {
            ClearCompareMarks(editor);
            for (const auto indicator : {sourceDifferenceIndicator, functionNameIndicator}) { editor->send(SCI_SETINDICATORCURRENT, indicator); editor->send(SCI_INDICATORCLEARRANGE, 0, editor->send(SCI_GETLENGTH)); }
        }
        for (auto* label : functionLabels_) label->clear();
        for (auto* gutter : gutters_) gutter->SetChunks({}, bufferGeneration_);
        details_->setTabVisible(1, false); bufferTimer_.start(); updateInputState();
    }
    void CompareWindow::compareInputBuffers()
    {
        if (!sourceEditing_ || !sourcePending_) return;
        if (bufferWatcher_.isRunning()) return;
        QVector<QByteArray> texts;
        try {
            for (int Side = 0; Side < editors_.size(); ++Side) {
                if (!changedInputs_[Side]) { texts.push_back(result_.inputs_.at(Side).utf8_); continue; }
                auto* editor = editors_[Side];
                const auto* bounded = dynamic_cast<BoundedEditor*>(editor);
                const auto snapshot = bounded ? bounded->ReserveSnapshot() : BoundedEditor::Admission{};
                texts.push_back(bytes(editor));
            }
        } catch (const std::exception& error) {
            sourcePending_ = false; sourceValid_ = false; inputError_ = QString::fromUtf8(error.what()); updateMerge(); return;
        }
        bufferCanceled_ = std::make_shared<std::atomic_bool>(false);
        bufferWatcher_.setFuture(QtConcurrent::run([input = request_, previous = result_, texts, cancel = bufferCanceled_, generation = bufferGeneration_] {
            Budget limits; limits.canceled_ = cancel.get(); limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            return BufferComparison{CompareOpenBuffers(input, previous, texts, limits), generation};
        }));
    }
    void CompareWindow::updateInputState()
    {
        if (!sourceEditing_ || editors_.isEmpty()) return;
        bool dirty = false;
        for (int i = 0; i < editors_.size(); ++i)
        {
            const bool changed = editors_[i]->send(SCI_GETMODIFY); dirty |= changed;
            if (i < inputSaveActions_.size()) inputSaveActions_[i]->setEnabled(!busy() && (changed || !result_.inputs_[i].exists_));
            if (i < formatLabels_.size())
            {
                const auto& input = result_.inputs_[i];
                formatLabels_[i]->setText(QString("%1 · %2%3").arg(input.encoding_, input.bom_ ? tr("BOM 있음") : tr("BOM 없음"), (input.exists_ ? QString{} : tr(" · 파일 없음 (저장 시 생성)")) + (changed ? tr(" · 수정됨 *") : QString{}) + syntaxLabel(i)));
            }
        }
        dirty_ = dirty; auto* active = editors_[activeInput_];
        save_->setText(tr("FILE %1 저장").arg(activeInput_ + 1)); save_->setEnabled(!busy() && (active->send(SCI_GETMODIFY) || !result_.inputs_[activeInput_].exists_));
        undo_->setEnabled(!busy() && active->send(SCI_CANUNDO)); redo_->setEnabled(!busy() && active->send(SCI_CANREDO));
        pairSelector_->setEnabled(!busy() && !sourcePending_ && sourceValid_);
        exportReport_->setEnabled(!busy() && !sourcePending_ && sourceValid_ && result_.completion_ == "Complete");
        alignRows_->setEnabled(scroll_ && !busy() && !sourcePending_ && sourceValid_ && !multi_);
        alignAll_->setEnabled(currentPair() && editors_.size() >= 3 && !busy());
        for (auto* action : encodingActions_) if (dirty_) action->setEnabled(false);
        exitCode_ = !inputError_.isEmpty() || !inputSaveError_.isEmpty() ? 2 : dirty_ || sourcePending_ ? 3 : result_.exitCode_;
        if (savingInput_ >= 0) state_->setText(tr("FILE %1 저장 중…").arg(savingInput_ + 1));
        else if (!inputSaveError_.isEmpty()) state_->setText(inputSaveError_);
        else if (!inputError_.isEmpty()) state_->setText(inputError_);
        else if (sourcePending_) state_->setText(tr("화면에 반영됨 — 차이 다시 계산 중…"));
        else if (dirty_) state_->setText(tr("수정됨 — FILE별 저장 또는 저장 명령으로 현재 문서 저장"));
        else if (result_.textComparison_["encodingOnly"].toBool()) state_->setText(tr("내용 동일 · 바이트 다름 (인코딩/BOM)"));
        else state_->setText(tr("비교 — %1").arg(result_.outcome_));
    }
    void CompareWindow::applyInputChunk(std::uint64_t Id, std::uint64_t Revision, Resolution Choice)
    {
        const auto* pair = currentPair(); if (!sourceEditing_ || !pair || Revision != bufferGeneration_ || !Id || Id > pair->changes_.size()) return;
        if (Choice != Resolution::Left && Choice != Resolution::Right) return;
        const auto change = pair->changes_[Id - 1]; const int from = Choice == Resolution::Left ? 0 : 1, to = 1 - from;
        auto* source = editors_[pair->inputs_[from]]; auto* target = editors_[pair->inputs_[to]];
        if (target->send(SCI_GETREADONLY)) return;
        const auto position = [](ScintillaEditBase* Editor, std::size_t Line) { const auto at = Editor->send(SCI_POSITIONFROMLINE, Line); return at < 0 ? Editor->send(SCI_GETLENGTH) : at; };
        const auto a = position(source, from ? change.otherBegin_ : change.begin_), b = position(source, from ? change.otherEnd_ : change.end_);
        const auto begin = position(target, to ? change.otherBegin_ : change.begin_), end = position(target, to ? change.otherEnd_ : change.end_);
        if (applySelectedChunk(source, target, a, b, begin, end, Id, Revision)) return;
        const auto replacement = bytes(source).mid(a, b - a); activeInput_ = pair->inputs_[to];
        const auto* bounded = dynamic_cast<BoundedEditor*>(target);
        const auto admission = bounded ? bounded->BeginEdit(std::uint64_t(replacement.size()), std::uint64_t(end - begin)) : std::shared_ptr<void>{};
        target->send(SCI_BEGINUNDOACTION); target->send(SCI_SETTARGETRANGE, begin, end);
        target->send(SCI_REPLACETARGET, uptr_t(replacement.size()), reinterpret_cast<sptr_t>(replacement.constData())); target->send(SCI_ENDUNDOACTION);
        target->send(SCI_SETSEL, begin + replacement.size(), begin + replacement.size()); target->setFocus(Qt::OtherFocusReason); updateMerge();
    }
    bool CompareWindow::applySelectedChunk(ScintillaEditBase* Source, ScintillaEditBase* Target,
        std::intptr_t SourceBegin, std::intptr_t SourceEnd, std::intptr_t TargetBegin, std::intptr_t TargetEnd,
        std::uint64_t Id, std::uint64_t Revision)
    {
        const auto selectedBegin = Source->send(SCI_GETSELECTIONSTART), selectedEnd = Source->send(SCI_GETSELECTIONEND);
        if (selectedBegin == selectedEnd && Source->send(SCI_GETSELECTIONS) == 1 && !Source->send(SCI_SELECTIONISRECTANGLE)) return false;
        if (Source->send(SCI_GETSELECTIONS) != 1 || Source->send(SCI_SELECTIONISRECTANGLE))
        { state_->setText(tr("범위 병합은 연속된 텍스트 선택을 사용하십시오.")); return true; }
        const auto begin = std::max(selectedBegin, SourceBegin), end = std::min(selectedEnd, SourceEnd);
        if (begin >= end || Target->send(SCI_GETREADONLY)) return true;
        const bool whole = begin == SourceBegin && end == SourceEnd;
        const auto* pair = currentPair();
        // Hold the projection across edits: the first mutation invalidates multi_.
        auto correspondence = pair ? pair->alignment_ : std::shared_ptr<const AlignmentMap>{};
        const bool shared = multi_ && pair;
        if (shared)
        {
            correspondence = multi_->Pair(Source, Target);
            if (!correspondence) { state_->setText(tr("전체 정렬이 끝난 뒤 범위 병합을 다시 시도하십시오.")); return true; }
        }
        if (correspondence && (shared || (!merge_ && correspondence->HasSimilarLines())))
        {
            const unsigned from = shared || Source == editors_[pair->inputs_[0]] ? 0 : 1, to = 1 - from;
            const auto position = [](ScintillaEditBase* Editor, std::size_t Line) {
                const auto at = Editor->send(SCI_POSITIONFROMLINE, Line); return at < 0 ? Editor->send(SCI_GETLENGTH) : at;
            };
            struct Replacement { sptr_t begin_, end_; QByteArray text_; };
            QVector<Replacement> replacements; const auto sourceText = bytes(Source);
            const auto& runs = correspondence->Runs();
            const auto firstLine = std::size_t(Source->send(SCI_LINEFROMPOSITION, begin));
            auto at = std::upper_bound(runs.begin(), runs.end(), firstLine,
                [from](std::size_t Line, const AlignmentRun& Run) { return Line < Run.end_[from]; });
            for (; at != runs.end(); ++at)
            {
                const auto& run = *at;
                if (run.begin_[from] == run.end_[from]) continue; // Preserve target-only rows.
                const auto runBegin = position(Source, run.begin_[from]), runEnd = position(Source, run.end_[from]);
                if (runBegin >= end) break;
                const auto first = std::max(begin, runBegin), last = std::min(end, runEnd); if (first >= last) continue;
                // A common-anchor projection may cross this pair's original chunk.
                // Do not clamp such a mapping into unrelated target text.
                if (shared && (position(Target, run.begin_[to]) < TargetBegin || position(Target, run.end_[to]) > TargetEnd))
                { state_->setText(tr("선택 범위의 대응이 청크 경계를 넘습니다. 범위를 줄이거나 청크 전체를 적용하십시오.")); return true; }
                const auto count = run.end_[to] - run.begin_[to];
                const auto mapPosition = [&](sptr_t At) {
                    const auto line = At == runEnd ? run.end_[from] : std::size_t(Source->send(SCI_LINEFROMPOSITION, At));
                    const auto offset = line - run.begin_[from];
                    if (offset >= count) return std::clamp(position(Target, run.end_[to]), TargetBegin, TargetEnd);
                    const auto destination = run.begin_[to] + offset;
                    const auto start = position(Target, destination);
                    if (At == runEnd) return std::clamp(start, TargetBegin, TargetEnd);
                    const auto characters = Source->send(SCI_COUNTCHARACTERS, position(Source, line), At);
                    const auto mapped = Target->send(SCI_POSITIONRELATIVE, start, characters);
                    const auto lineEnd = Target->send(SCI_GETLINEENDPOSITION, destination);
                    return std::clamp(mapped < 0 ? lineEnd : std::min(mapped, lineEnd), TargetBegin, TargetEnd);
                };
                replacements.push_back({mapPosition(first), mapPosition(last), sourceText.mid(first, last - first)});
            }
            if (replacements.isEmpty()) return true;
            sptr_t cursor = replacements.back().begin_ + replacements.back().text_.size();
            for (qsizetype i = 0; i + 1 < replacements.size(); ++i) cursor += replacements[i].text_.size() - (replacements[i].end_ - replacements[i].begin_);
            if (merge_)
            {
                std::vector<MergeController::RangeReplacement> ranges;
                for (const auto& replacement : replacements) ranges.push_back({std::size_t(replacement.begin_), std::size_t(replacement.end_), replacement.text_});
                merge_->ReplaceRanges(Id, Revision, ranges);
                Target->send(SCI_SETSEL, cursor, cursor); Target->setFocus(Qt::OtherFocusReason); updateMerge(); return true;
            }
            std::uint64_t inserted = 0, removed = 0;
            for (const auto& replacement : replacements) { inserted += std::uint64_t(replacement.text_.size()); removed += std::uint64_t(replacement.end_ - replacement.begin_); }
            const auto* bounded = dynamic_cast<BoundedEditor*>(Target);
            const auto admission = bounded ? bounded->BeginEdit(inserted, removed) : std::shared_ptr<void>{};
            activeInput_ = editors_.indexOf(Target); Target->send(SCI_BEGINUNDOACTION);
            // Snapshot all ranges before the first mutation invalidates comparison state.
            for (auto it = replacements.crbegin(); it != replacements.crend(); ++it)
            {
                Target->send(SCI_SETTARGETRANGE, it->begin_, it->end_);
                Target->send(SCI_REPLACETARGET, uptr_t(it->text_.size()), reinterpret_cast<sptr_t>(it->text_.constData()));
            }
            Target->send(SCI_ENDUNDOACTION); Target->send(SCI_SETSEL, cursor, cursor);
            Target->setFocus(Qt::OtherFocusReason); updateMerge(); return true;
        }
        // Align selected document lines from the chunk's first line. Do not use
        // proportional scroll mapping: it would overwrite unselected target rows.
        const auto sourceLine = Source->send(SCI_LINEFROMPOSITION, SourceBegin);
        const auto targetLine = Target->send(SCI_LINEFROMPOSITION, TargetBegin);
        const auto map = [&](sptr_t Position) {
            const auto line = Source->send(SCI_LINEFROMPOSITION, Position);
            const auto destination = targetLine + line - sourceLine;
            const auto start = Target->send(SCI_POSITIONFROMLINE, destination);
            if (start < 0 || start >= TargetEnd) return TargetEnd;
            const auto chars = Source->send(SCI_COUNTCHARACTERS, Source->send(SCI_POSITIONFROMLINE, line), Position);
            const auto at = Target->send(SCI_POSITIONRELATIVE, start, chars);
            const auto lineEnd = Target->send(SCI_GETLINEENDPOSITION, destination);
            return std::clamp(at < 0 ? lineEnd : std::min(at, lineEnd), TargetBegin, TargetEnd);
        };
        const auto destinationBegin = whole ? TargetBegin : map(begin), destinationEnd = whole ? TargetEnd : map(end);
        const auto replacement = bytes(Source).mid(begin, end - begin);
        if (merge_) merge_->ReplaceRange(Id, Revision, destinationBegin, destinationEnd, replacement);
        else
        {
            activeInput_ = editors_.indexOf(Target);
            const auto* bounded = dynamic_cast<BoundedEditor*>(Target);
            const auto admission = bounded ? bounded->BeginEdit(std::uint64_t(replacement.size()), std::uint64_t(destinationEnd - destinationBegin)) : std::shared_ptr<void>{};
            Target->send(SCI_BEGINUNDOACTION); Target->send(SCI_SETTARGETRANGE, destinationBegin, destinationEnd);
            Target->send(SCI_REPLACETARGET, uptr_t(replacement.size()), reinterpret_cast<sptr_t>(replacement.constData()));
            Target->send(SCI_ENDUNDOACTION);
        }
        Target->send(SCI_SETSEL, destinationBegin + replacement.size(), destinationBegin + replacement.size());
        Target->setFocus(Qt::OtherFocusReason); updateMerge(); return true;
    }
    void CompareWindow::saveInput(int Index)
    {
        if (!sourceEditing_ || busy() || Index < 0 || Index >= result_.inputs_.size() || (!editors_[Index]->send(SCI_GETMODIFY) && result_.inputs_[Index].exists_)) return;
        savingInput_ = Index; activeInput_ = Index; inputSaveError_.clear();
        const auto text = bytes(editors_[Index]);
        for (auto* editor : editors_) editor->send(SCI_SETREADONLY, 1);
        inputSaveWatcher_.setFuture(QtConcurrent::run([original = result_.inputs_[Index], text, timeout = request_.timeoutMs_] {
            Budget limits; limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
            return SaveInputBuffer(original, text, limits);
        }));
        updateMerge();
    }
    void CompareWindow::inputUndo(bool Redo)
    {
        if (busy()) return;
        if (extensionView_) { extensionView_->Undo(Redo); return; }
        auto* editor = sourceEditing_ && !editors_.isEmpty() ? editors_[activeInput_] : output_;
        if (editor) editor->send(Redo ? SCI_REDO : SCI_UNDO);
    }
}
