#pragma once

/// 모듈
#include "remoteDocument.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/FindReplaceWidget.h"

/// 플랫폼/프레임워크 헤더파일
#include <Scintilla.h>
#include <QAbstractScrollArea>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QScrollBar>
#include <QToolBar>
#include <QTimer>
#include <QStringConverter>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::document
{
    // Scintilla still owns selection, copy, highlighting and local scrolling.
    // Its document is a moving window. Only the outer scrollbar uses file offsets.
    class RemoteViewport final : public QObject
    {
        static constexpr int Block = remote::ViewRanges::Block;
        using Page = RemoteDocument::Page;
        using Result = storage::Result<Page>;
        std::shared_ptr<RemoteDocument> document_;
        QTextView *view_;
        ScintillaQtDirectBackend *editor_;
        QScrollBar *bar_;
        QAction *notice_;
        QString encoding_;
        qint64 size_, start_ = 0, firstLine_ = 0, target_ = 0;
        QByteArray raw_;
        std::stop_source cancel_;
        bool changing_ = false, pending_ = false;
        QMap<qint64, qint64> lines_{{0, 0}};
        std::function<void()> changed_, reload_;

        // Trim incomplete characters only at the two outer edges.
        static Result page(const std::shared_ptr<RemoteDocument> &Doc, const QString &Encoding,
                           qint64 At, storage::OperationContext C)
        {
            const auto Size = Doc->ranges_->Size();
            auto Start = (std::max)(0LL, At - Block / 2) / 4 * 4;
            auto Data = Doc->ranges_->Read(Start, int((std::min)(Size - Start, qint64(Block))), C);
            if (!Data.HasValue()) return Data.Failure();
            auto &Bytes = Data.Value();
            if (!Encoding.startsWith("UTF-16") && !Encoding.startsWith("UTF-32")) {
                auto First = Bytes.indexOf('\n');
                if (Start && First >= 0 && First < At - Start) {
                    Start += First + 1;
                    Bytes.remove(0, First + 1);
                }
                auto Last = Bytes.lastIndexOf('\n');
                if (Start + Bytes.size() < Size && Last > At - Start) Bytes.truncate(Last + 1);
            }
            for (int Head = 0; Head <= (Start ? 3 : 0); ++Head) {
                for (int Tail = 0; Tail <= (Start + Bytes.size() < Size ? 3 : 0); ++Tail) {
                    if (Bytes.size() <= Head + Tail) break;
                    TextInput Input;
                    Input.bytes_ = Bytes.sliced(Head, Bytes.size() - Head - Tail);
                    auto Text = DecodeTextInput(std::move(Input), Encoding);
                    if (Text.HasValue()) return Page{Start + Head, At, 0, std::move(Text.Value())};
                }
            }
            return storage::Error{storage::ErrorCategory::InvalidRequest, "document-text-encoding"};
        }
        void numbers(qint64 Base)
        {
            firstLine_ = Base;
            view_->setProperty("remoteLine", Base);
            editor_->setProperty("remoteLine", Base);
            editor_->Send(SCI_SETMARGINTYPEN, 0, SC_MARGIN_RTEXT);
            editor_->Send(SCI_MARGINTEXTCLEARALL);
            if (Base >= 0) {
                if (lines_.size() >= 512) lines_.erase(std::next(lines_.begin()));
                lines_[start_] = Base;
                const auto Rows = editor_->lineCount();
                const auto Width = QLocale().toString(Base + Rows).toUtf8();
                editor_->Send(SCI_SETMARGINWIDTHN, 0, editor_->Send(SCI_TEXTWIDTH, STYLE_LINENUMBER,
                    reinterpret_cast<qintptr>(Width.constData())) + view_->fontMetrics().horizontalAdvance(' '));
                for (int Row = 0; Row < Rows; ++Row) {
                    const auto Text = QLocale().toString(Base + Row + 1).toUtf8();
                    editor_->Send(SCI_MARGINSETTEXT, Row, reinterpret_cast<qintptr>(Text.constData()));
                    editor_->Send(SCI_MARGINSETSTYLE, Row, STYLE_LINENUMBER);
                }
            }
            changed_();
        }
        void count()
        {
            const auto Known = lines_.value(start_, -1);
            numbers(Known);
            if (Known >= 0 || encoding_.startsWith("UTF-16") || encoding_.startsWith("UTF-32")) return;
            auto *Watcher = new QFutureWatcher<qint64>(this);
            const auto Stop = cancel_.get_token();
            connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Stop] {
                Watcher->deleteLater();
                if (!Stop.stop_requested() && Watcher->result() >= 0) numbers(Watcher->result());
            });
            Watcher->setFuture(QtConcurrent::run([Doc = document_, Offset = start_, Stop] {
                storage::OperationContext C;
                C.stopToken_ = Stop;
                auto Lines = Doc->Lines(Offset, C);
                return Lines.HasValue() && Lines.Value() <= Offset ? Lines.Value() : qint64(-1);
            }));
        }
        qint64 offset(qint64 Position) const
        {
            if (encoding_ == "UTF-8") return start_ + Position + (start_ == 0 && raw_.startsWith("\xef\xbb\xbf") ? 3 : 0);
            QStringEncoder Encoder(encoding_.toLatin1().constData());
            const QByteArray Encoded = Encoder(QString::fromUtf8(editor_->textRangeUtf8(0, Position)));
            return start_ + Encoded.size();
        }
        void apply(Page Data)
        {
            changing_ = true;
            QSignalBlocker BlockSignals(view_);
            if (Data.start_ >= start_ && Data.start_ < start_ + raw_.size() && firstLine_ >= 0 &&
                !encoding_.startsWith("UTF-16") && !encoding_.startsWith("UTF-32"))
                lines_[Data.start_] = firstLine_ + QByteArrayView(raw_).first(Data.start_ - start_).count('\n');
            start_ = Data.start_;
            raw_ = std::move(Data.input_.bytes_);
            view_->setProperty("remoteStart", start_);
            view_->setProperty("remoteEncoding", encoding_);
            editor_->setReadOnly(false);
            const auto &Utf8 = Data.input_.utf8_;
            editor_->SetTextUtf8(Utf8, Data.input_.text_.size());
            editor_->setModified(false);
            editor_->setReadOnly(true);
            auto Position = qBound<qint64>(0, Data.target_ - start_, Utf8.size());
            if (Data.target_ == size_) Position = Utf8.size();
            else if (encoding_ != "UTF-8") {
                QStringDecoder Decoder(encoding_.toLatin1().constData());
                const QString Prefix = Decoder(QByteArrayView(raw_).first(qBound<qint64>(0, Data.target_ - start_, raw_.size())));
                Position = Prefix.toUtf8().size();
            } else if (!start_ && Data.input_.bom_) Position = qMax(0LL, Position - 3);
            editor_->Send(SCI_SETSEL, Position, Position + Data.match_);
            editor_->Send(SCI_SETFIRSTVISIBLELINE, editor_->Send(SCI_LINEFROMPOSITION, Position));
            editor_->Send(SCI_SCROLLCARET);
            changing_ = false;
            bar_->setValue(int(double(Data.target_) / size_ * bar_->maximum()));
            if (Data.line_ >= 0) numbers(Data.line_);
            else count();
        }
        void request(qint64 At, FindReplaceWidget *Find = nullptr)
        {
            cancel_.request_stop();
            cancel_ = {};
            const auto Stop = cancel_.get_token();
            target_ = qBound(0LL, At, size_);
            pending_ = true;
            notice_->setVisible(false);
            auto *Watcher = new QFutureWatcher<Result>(this);
            auto Progress = std::make_shared<std::atomic<qint64>>(target_);
            QRegularExpression Pattern;
            if (Find) {
                const auto Word = Find->isRegex() ? Find->searchText() : QRegularExpression::escape(Find->searchText());
                Pattern.setPattern(Find->isWholeWord() ? "\\b(?:" + Word + ")\\b" : Word);
                if (!Find->isCaseSensitive()) Pattern.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
                auto *Timer = new QTimer(Watcher);
                connect(Timer, &QTimer::timeout, this, [=, this] {
                    if (!Stop.stop_requested()) Find->SetProgress(tr("찾는 중 %1%").arg(int(100. * Progress->load() / size_)));
                });
                Timer->start(100);
            }
            connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Stop, Find] {
                Watcher->deleteLater();
                if (Stop.stop_requested()) return;
                pending_ = false;
                if (Find) Find->SetProgress({});
                auto Data = Watcher->result();
                if (Data.HasValue()) apply(std::move(Data.Value()));
                else if (Find && Data.Failure().code_ == "view.no-match") Find->setMatchCount(0);
                else {
                    const bool Stale = Data.Failure().category_ == storage::ErrorCategory::StaleRevision;
                    notice_->setProperty("reload", Stale);
                    notice_->setText(hc::ui::DescribeDocumentError(Stale ? QStringLiteral("view.changed")
                        : QString::fromStdString(Data.Failure().code_)).description_ + (Stale ? tr(" · 다시 읽기") : tr(" · 다시 시도")));
                    notice_->setVisible(true);
                    changed_();
                }
            });
            Watcher->setFuture(QtConcurrent::run([Doc = document_, Encoding = encoding_, At = target_,
                                                   Search = bool(Find), Pattern, Stop, Progress]() mutable -> Result {
                storage::OperationContext C;
                C.stopToken_ = Stop;
                if (Doc->server_.peer_) return Doc->PeerPage(At, Encoding, C, Pattern.pattern(),
                    Pattern.patternOptions().testFlag(QRegularExpression::CaseInsensitiveOption), Progress.get());
                if (!Search) return page(Doc, Encoding, At, C);
                while (At < Doc->ranges_->Size() && !Stop.stop_requested()) {
                    auto Data = page(Doc, Encoding, At, C);
                    if (!Data.HasValue()) return Data;
                    auto &P = Data.Value();
                    QStringDecoder Decoder(Encoding.toLatin1().constData());
                    const QString Prefix = Decoder(QByteArrayView(P.input_.bytes_).first(qBound<qint64>(0, At - P.start_, P.input_.bytes_.size())));
                    auto Match = Pattern.match(P.input_.text_, Prefix.size());
                    if (Match.hasMatch()) {
                        QStringEncoder Encoder(Encoding.toLatin1().constData());
                        const QByteArray Before = Encoder(P.input_.text_.first(Match.capturedStart()));
                        P.target_ = P.start_ + Before.size() + (P.input_.bom_ && Encoding == "UTF-8" ? 3 : 0);
                        P.match_ = Match.captured().toUtf8().size();
                        return Data;
                    }
                    auto End = P.start_ + P.input_.bytes_.size();
                    if (End == Doc->ranges_->Size()) break;
                    At = qMax(At + 1, End - qMin<qint64>(4096, (End - At) / 2));
                    *Progress = At;
                }
                return storage::Error{storage::ErrorCategory::NotFound, "view.no-match"};
            }));
        }
        bool eventFilter(QObject *, QEvent *Event) override
        {
            if (Event->type() == QEvent::KeyPress) {
                auto *Key = static_cast<QKeyEvent *>(Event);
                if (Key->matches(QKeySequence::MoveToEndOfDocument)) { request(size_); return true; }
                if (Key->matches(QKeySequence::MoveToStartOfDocument)) { request(0); return true; }
            }
            return false;
        }
      public:
        RemoteViewport(QTextView *View, QToolBar *Bar, std::shared_ptr<RemoteDocument> Doc, const TextInput &Input,
                       std::function<void()> Changed, std::function<void()> Reload)
            : QObject(View), document_(std::move(Doc)), view_(View),
              editor_(static_cast<ScintillaQtDirectBackend *>(View->Backend())), bar_(new QScrollBar(Qt::Vertical, View)),
              notice_(Bar->addAction(QString())), encoding_(Input.encoding_), size_(document_->ranges_->Size()),
              raw_(Input.bytes_), changed_(std::move(Changed)), reload_(std::move(Reload))
        {
            notice_->setVisible(false);
            connect(notice_, &QAction::triggered, this, [this] {
                if (notice_->property("reload").toBool()) reload_(); else request(target_);
            });
            auto *Layout = static_cast<QVBoxLayout *>(View->layout());
            auto *Body = editor_->widget();
            const int Index = Layout->indexOf(Body);
            Layout->removeWidget(Body);
            auto *Row = new QHBoxLayout;
            Row->setSpacing(0);
            Row->addWidget(Body);
            Row->addWidget(bar_);
            Layout->insertLayout(Index, Row, 1);
            editor_->Send(SCI_SETVSCROLLBAR, false);
            Body->installEventFilter(this);
            editor_->scrollArea()->viewport()->installEventFilter(this);
            bar_->setRange(0, int(qMin<qint64>(size_, INT_MAX)));
            bar_->setPageStep(qMax(1, int(double(bar_->maximum()) * 2048 / size_)));
            bar_->setTracking(false);
            connect(bar_, &QScrollBar::actionTriggered, this, [this] {
                request(qint64(double(bar_->sliderPosition()) / bar_->maximum() * size_));
            });
            connect(editor_, &ITextEditorBackend::viewportScrolled, this, [this] {
                if (pending_ || changing_) return;
                const auto Top = offset(editor_->Send(SCI_POSITIONFROMLINE, editor_->firstVisibleLine()));
                const bool End = editor_->isScrolledToEnd();
                if ((Top == start_ && start_ > 0) || (End && start_ + raw_.size() < size_))
                    request(Top);
                else bar_->setValue(End ? bar_->maximum() : int(double(Top) / size_ * bar_->maximum()));
            });
            if (auto *Find = View->findChild<FindReplaceWidget *>()) {
                connect(View, &QTextView::RemoteFindNext, this, [this, Find] {
                    request(offset(editor_->Send(SCI_GETSELECTIONEND)), Find);
                });
                connect(Find, &FindReplaceWidget::CancelRequested, this, [this, Find] {
                    cancel_.request_stop(); pending_ = false; Find->SetProgress({});
                });
            }
            for (auto *Action : View->findChildren<QAction *>()) {
                if (Action->objectName() == "text.goToLine" || Action->objectName().contains("sort", Qt::CaseInsensitive)) {
                    Action->setEnabled(false);
                    Action->setToolTip(tr("파일 전체를 읽어야 사용할 수 있습니다."));
                }
            }
            view_->setProperty("remoteStart", 0);
            view_->setProperty("remoteEncoding", encoding_);
            numbers(0);
        }
        ~RemoteViewport() override { cancel_.request_stop(); }
    };
}
