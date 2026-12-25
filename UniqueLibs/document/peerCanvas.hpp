#pragma once

/// 모듈
#include "remoteDocument.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QApplication>
#include <QClipboard>
#include <QColorSpace>
#include <QFutureWatcher>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTimer>
#include <QToolBar>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::document
{
// The graphics scene contains only visible tiles. Glyph positions stay in page
// coordinates when the user zooms or changes the device pixel ratio.
class PeerCanvas final : public QObject
{
    std::shared_ptr<RemoteDocument> document_;
    QGraphicsScene scene_;
    QGraphicsView* view_;
    QLineEdit* find_ = nullptr;
    QAction* retry_;
    QTimer timer_;
    std::stop_source cancel_;
    std::function<void()> changed_;
    QPointF anchor_;
    QList<QGraphicsItem*> highlights_;
    QString selection_;
    int match_ = -1;
    bool selecting_ = false, fitting_ = true;
    double zoom_ = 1;
    int nextPage_ = 0;
    QSize output_;
    QRect shown_;

    void select(int Start, int Length)
    {
        qDeleteAll(highlights_);
        highlights_.clear();
        selection_ = sheet_.text_.mid(Start, Length);
        auto Color = view_->palette().highlight().color();
        Color.setAlpha(90);
        for (int I = Start; I < Start + Length; ++I) {
            const auto Box = sheet_.boxes_.at(I);
            if (!Box.isEmpty()) highlights_ << scene_.addRect(Box, Qt::NoPen, Color);
        }
        changed_();
    }
    void find(int Step)
    {
        auto Word = find_->text();
        if (Word.isEmpty()) { select(0, 0); return; }
        auto& Text = sheet_.text_;
        auto At = Step < 0 ? Text.lastIndexOf(Word, match_ - 1, Qt::CaseInsensitive)
                           : Text.indexOf(Word, match_ + 1, Qt::CaseInsensitive);
        if (At < 0) At = Step < 0 ? Text.lastIndexOf(Word, -1, Qt::CaseInsensitive) : Text.indexOf(Word, 0, Qt::CaseInsensitive);
        match_ = int(At);
        select(At < 0 ? 0 : int(At), At < 0 ? 0 : Word.size());
        if (At >= 0) view_->ensureVisible(sheet_.boxes_.at(At));
    }
    bool eventFilter(QObject*, QEvent* Event) override
    {
        if (Event->type() == QEvent::Resize) {
            if (fitting_) fit();
            timer_.start();
        }
        if (!sheet_.pdf_) return false;
        if (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseMove || Event->type() == QEvent::MouseButtonRelease) {
            auto* Mouse = static_cast<QMouseEvent*>(Event);
            auto Point = view_->mapToScene(Mouse->position().toPoint());
            if (Event->type() == QEvent::MouseButtonPress && Mouse->button() == Qt::LeftButton) {
                anchor_ = Point;
                selecting_ = true;
            }
            if (!selecting_) return false;
            auto Box = QRectF(anchor_, Point).normalized().adjusted(-1, -1, 1, 1);
            int First = -1, Last = -1;
            for (int I = 0; I < sheet_.boxes_.size(); ++I) {
                if (!sheet_.boxes_[I].intersects(Box)) continue;
                if (First < 0) First = I;
                Last = I;
            }
            if (First >= 0) select(First, Last - First + 1);
            else select(0, 0);
            if (Event->type() == QEvent::MouseButtonRelease) selecting_ = false;
            return true;
        }
        return false;
    }
    void fit()
    {
        auto Room = view_->viewport()->size() - QSize(4, 4);
        auto Size = sheet_.original_;
        if (Room.isEmpty() || Size.isEmpty()) return;
        zoom_ = qMin(double(Room.width()) / Size.width(), double(Room.height()) / Size.height());
        view_->setTransform(QTransform::fromScale(zoom_, zoom_));
    }
    void page(int Number)
    {
        if (!document_ || Number < 0 || Number >= sheet_.pages_) return;
        Cancel();
        timer_.stop();
        nextPage_ = Number;
        cancel_ = {};
        auto Stop = cancel_.get_token();
        auto* Work = new QFutureWatcher<storage::Result<PeerSheet>>(this);
        connect(Work, &QFutureWatcherBase::finished, this, [this, Work, Stop] {
            Work->deleteLater();
            if (Stop.stop_requested()) return;
            auto Result = Work->result();
            if (!Result.HasValue()) { retry_->setVisible(true); return; }
            scene_.clear();
            highlights_.clear();
            selection_.clear();
            sheet_ = std::move(Result.Value());
            match_ = -1;
            shown_ = {};
            scene_.setSceneRect(QRectF(QPointF(), sheet_.original_));
            if (fitting_) fit();
            timer_.start();
            changed_();
        });
        Work->setFuture(QtConcurrent::run([Doc = document_, Number, Stop] {
            storage::OperationContext C;
            C.stopToken_ = Stop;
            return Doc->Sheet(true, Number, C);
        }));
    }
    void refresh()
    {
        if (!document_ || nextPage_ != sheet_.page_) return;
        auto Ratio = view_->devicePixelRatioF();
        auto Size = (sheet_.original_ * (zoom_ * Ratio)).expandedTo(QSize(1, 1));
        auto Visible = view_->mapToScene(view_->viewport()->rect()).boundingRect();
        auto Scale = QTransform::fromScale(double(Size.width()) / sheet_.original_.width(), double(Size.height()) / sheet_.original_.height());
        auto Area = Scale.mapRect(Visible).toAlignedRect().intersected(QRect(QPoint(), Size));
        if (Area.isEmpty() || (output_ == Size && shown_ == Area)) return;
        Cancel();
        cancel_ = {};
        auto Stop = cancel_.get_token();
        output_ = Size;
        shown_ = Area;
        retry_->setVisible(false);
        auto* Work = new QFutureWatcher<QImage>(this);
        connect(Work, &QFutureWatcherBase::finished, this, [this, Work, Stop, Scale, Area] {
            Work->deleteLater();
            if (Stop.stop_requested()) return;
            const auto Image = Work->result();
            if (Image.isNull()) { shown_ = {}; retry_->setVisible(true); return; }
            for (auto* Item : scene_.items()) if (Item->type() == QGraphicsPixmapItem::Type) delete Item;
            auto* Item = scene_.addPixmap(QPixmap::fromImage(Image));
            Item->setTransformationMode(Qt::SmoothTransformation);
            Item->setTransform(Scale.inverted());
            Item->setPos(Scale.inverted().map(QPointF(Area.topLeft())));
            Item->setZValue(-1);
            view_->setProperty("peerTile", Area);
            changed_();
        });
        Work->setFuture(QtConcurrent::run([Doc = document_, Pdf = sheet_.pdf_, Page = sheet_.page_, Stop, Area, Size]() -> QImage {
            if (qint64(Area.width()) * Area.height() > 16777216) return {};
            QImage Image(Area.size(), QImage::Format_RGBA8888);
            if (Image.isNull()) return {};
            storage::OperationContext C;
            C.stopToken_ = Stop;
            for (int Y = Area.top(); Y <= Area.bottom(); Y += 448) {
                for (int X = Area.left(); X <= Area.right(); X += 448) {
                    auto Tile = Area.intersected(QRect(X, Y, 448, 448));
                    if (Stop.stop_requested()) return {};
                    auto Reply = Doc->Picture(Pdf, Page, Size, Tile, C);
                    if (!Reply.HasValue()) return {};
                    auto Bytes = Reply.Value().value(6).toByteArray();
                    const int Stride = Tile.width() * 4;
                    if (Bytes.size() != Stride * Tile.height()) return {};
                    Doc->ranges_->RecordPage(Bytes.size());
                    for (int I = 0; I < Tile.height(); ++I)
                        memcpy(Image.scanLine(Y - Area.top() + I) + 4 * (X - Area.left()), Bytes.constData() + Stride * I, Stride);
                }
            }
            Image.setColorSpace(QColorSpace::SRgb);
            return Image;
        }));
    }

public:
    PeerSheet sheet_;
    PeerCanvas(QWidget* Parent, QToolBar* Bar, PeerSheet Sheet, std::function<void()> Changed)
        : QObject(Parent), view_(new QGraphicsView(&scene_, Parent)), changed_(std::move(Changed)), sheet_(std::move(Sheet))
    {
        view_->setObjectName("peerCanvas");
        scene_.setSceneRect(QRectF(QPointF(), sheet_.original_));
        timer_.setInterval(80);
        timer_.setSingleShot(true);
        connect(&timer_, &QTimer::timeout, this, &PeerCanvas::refresh);
        for (auto* Scroll : {view_->horizontalScrollBar(), view_->verticalScrollBar()})
            connect(Scroll, &QScrollBar::valueChanged, this, [this] { timer_.start(); });
        view_->viewport()->installEventFilter(this);
        auto Button = [&](QString Name, QString Id) {
            auto* Action = Bar->addAction(Name);
            Action->setObjectName(Id);
            connect(Action, &QAction::triggered, this, [this, Id] { Run(Id); });
        };
        if (sheet_.pdf_) {
            Button(tr("이전 쪽"), "pdf.pagePrevious");
            Button(tr("다음 쪽"), "pdf.pageNext");
            find_ = new QLineEdit(Bar);
            find_->setPlaceholderText(tr("현재 쪽에서 찾기"));
            Bar->addWidget(find_);
            connect(find_, &QLineEdit::returnPressed, this, [this] { find(1); });
        } else view_->setDragMode(QGraphicsView::ScrollHandDrag);
        Button(tr("축소"), "view.zoomOut");
        Button("100%", "view.zoomReset");
        Button(tr("확대"), "view.zoomIn");
        Button(tr("창에 맞춤"), "view.fit");
        retry_ = Bar->addAction(tr("다시 시도"));
        retry_->setVisible(false);
        connect(retry_, &QAction::triggered, this, [this] { if (nextPage_ != sheet_.page_) page(nextPage_); else refresh(); });
    }
    ~PeerCanvas() override { Cancel(); delete view_; }
    QWidget* Widget() const { return view_; }
    void Attach(std::shared_ptr<RemoteDocument> Doc) { document_ = std::move(Doc); fit(); timer_.start(); }
    void Cancel() { cancel_.request_stop(); timer_.stop(); }
    int Percent() const { return qRound(zoom_ * view_->devicePixelRatioF() * 100); }
    bool CanRun(const QString& Id) const
    {
        if (Id == "edit.copy") return !selection_.isEmpty();
        return Id.contains(".zoom") || Id == "view.fit" || (sheet_.pdf_ && QStringList{"pdf.pageNext", "pdf.pagePrevious",
            "pdf.first", "pdf.last", "pdf.find", "pdf.findNext", "pdf.findPrev"}.contains(Id));
    }
    bool Run(const QString& Id)
    {
        if (!CanRun(Id)) return false;
        if (Id == "edit.copy") QApplication::clipboard()->setText(selection_);
        else if (Id == "pdf.find") { find_->setFocus(); find_->selectAll(); }
        else if (Id.startsWith("pdf.find")) find(Id == "pdf.findNext" ? 1 : -1);
        else if (Id.startsWith("pdf.page")) page(sheet_.page_ + (Id == "pdf.pageNext" ? 1 : -1));
        else if (Id == "pdf.first" || Id == "pdf.last") page(Id == "pdf.first" ? 0 : sheet_.pages_ - 1);
        else {
            fitting_ = Id == "view.fit";
            if (fitting_) fit();
            else {
                const auto Ratio = view_->devicePixelRatioF();
                const auto Max = 65536. / qMax(sheet_.original_.width(), sheet_.original_.height());
                zoom_ = qMin(Max, Id.endsWith("Reset") ? 1. : qBound(0.01, zoom_ * Ratio * (Id.endsWith("In") ? 1.25 : 0.8), 16.)) / Ratio;
                view_->setTransform(QTransform::fromScale(zoom_, zoom_));
            }
            timer_.start();
            changed_();
        }
        return true;
    }
};
}
