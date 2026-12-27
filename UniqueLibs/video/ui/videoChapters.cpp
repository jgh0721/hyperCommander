#include "stdafx.h"
#include "videoChapters.hpp"

/// 모듈
#include "videoCommands.hpp"
#include "videoControls.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Label.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    class ChapterDelegate final : public QStyledItemDelegate
    {
      public:
        using QStyledItemDelegate::QStyledItemDelegate;
        void paint(QPainter *P, const QStyleOptionViewItem &O, const QModelIndex &Index) const override
        {
            using fm::style::Token;
            auto &T = fm::style::themeColorsFor(O.widget);
            auto R = O.rect.adjusted(16, 0, -16, 0);
            auto Active = Index.data(Qt::UserRole + 1).toBool();
            P->save();
            P->setClipRect(O.rect);
            if (Active || O.state.testFlag(QStyle::State_MouseOver))
                P->fillRect(O.rect, Active ? T[Token::AccentSoft] : VideoHover(O.widget));
            if (O.state.testFlag(QStyle::State_HasFocus) && O.state.testFlag(QStyle::State_KeyboardFocusChange))
            {
                P->setPen(T[Token::Focus]);
                P->drawRect(O.rect.adjusted(1, 1, -2, -2));
            }
            QRect Pic(R.x(), R.y() + 9, 80, 45);
            P->save();
            P->setRenderHint(QPainter::Antialiasing);
            QPainterPath Clip;
            Clip.addRoundedRect(Pic, 2, 2);
            P->setClipPath(Clip, Qt::IntersectClip);
            P->fillRect(Pic, QColor("#0F0F0D"));
            auto Image = Index.data(Qt::DecorationRole).value<QImage>();
            if (!Image.isNull())
                P->drawImage(Pic, Image);
            P->restore();
            R.setLeft(R.left() + 92);
            P->setPen(T[Token::Fg]);
            P->setFont(fm::style::pixelFont(O.font, 15, Active ? QFont::Bold : QFont::Normal));
            P->drawText(R.adjusted(0, 13, 0, -31), Qt::AlignVCenter,
                        P->fontMetrics().elidedText(Index.data().toString(), Qt::ElideRight, R.width()));
            P->setFont(fm::style::pixelFont(O.font, 12));
            P->setPen(T[Token::Fg2]);
            P->drawText(R.adjusted(0, 35, 0, -13), Qt::AlignVCenter, VideoTime(Index.data(Qt::UserRole).toLongLong()));
            P->restore();
        }
    };
    class ChapterHeader final : public QWidget
    {
      public:
        explicit ChapterHeader(QWidget *Parent) : QWidget(Parent) {}

      protected:
        void paintEvent(QPaintEvent *) override
        {
            using fm::style::Token;
            const auto &T = fm::style::themeColorsFor(this);
            QPainter P(this);
            P.fillRect(rect(), T[Token::Surface]);
        }
    };
    VideoChapters::VideoChapters(IVideoSession *Session, QWidget *Parent) : QListWidget(Parent), session_(Session)
    {
        setObjectName("video.chapters");
        BindVideoFont(this, 15);
        setAccessibleName(tr("챕터"));
        setFrameShape(QFrame::NoFrame);
        setViewportMargins(0, 32, 0, 0);
        auto Header = new ChapterHeader(this);
        count_ = new fm::ui::Label({}, fm::ui::Label::Meta, Header);
        hint_ = new fm::ui::Label(tr("Ctrl+PgUp · PgDn"), fm::ui::Label::Minor, Header);
        hint_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        setItemDelegate(new ChapterDelegate(this));
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(Session, &IVideoSession::InfoChanged, this, &VideoChapters::refresh);
        connect(Session, &IVideoSession::PositionChanged, this, &VideoChapters::highlight);
        connect(Session, &IVideoSession::SnapshotChanged, this, &VideoChapters::highlight);
        connect(Session, &IVideoSession::ThumbnailReady, this, [this](qint64 Id, qint64, const QImage &Image) {
            if (!pending_.contains(Id))
                return;
            auto Row = pending_.take(Id);
            if (auto Item = item(Row))
            {
                Item->setData(Qt::DecorationRole, Image);
                Item->setData(Qt::UserRole + 2, true);
            }
            requestVisible();
        });
        auto Go = [this](QListWidgetItem *Item) {
            if (session_ && Item)
                session_->SeekTo(Item->data(Qt::UserRole).toLongLong());
        };
        connect(this, &QListWidget::itemClicked, this, Go);
        connect(this, &QListWidget::itemActivated, this, Go);
        refresh();
        BindVideoStyle(this, [this] { placeHeader(); });
    }
    void VideoChapters::SetNetwork(bool Network)
    {
        network_ = Network;
        requestVisible();
    }
    void VideoChapters::refresh()
    {
        if (!session_)
            return;
        pending_.clear();
        active_ = -1;
        clear();
        int Index = 0;
        for (auto &C : session_->Info().chapters_)
        {
            ++Index;
            auto Item = new QListWidgetItem(C.title_.isEmpty() ? tr("챕터 %1").arg(Index) : C.title_, this);
            Item->setSizeHint({1, 64});
            Item->setData(Qt::UserRole, C.startMs_);
            Item->setToolTip(Item->text() + "  " + VideoTime(C.startMs_));
            Item->setData(Qt::AccessibleTextRole, Item->toolTip());
        }
        count_->setText(tr("챕터 %1개").arg(count()));
        placeHeader();
        highlight();
        requestVisible();
    }
    void VideoChapters::highlight()
    {
        if (!session_)
            return;
        int At = CurrentChapter(session_->Info(), session_->Snapshot().positionMs_);
        if (At == active_)
            return;
        if (auto Previous = item(active_))
            Previous->setData(Qt::UserRole + 1, false);
        active_ = At;
        if (auto Current = item(active_))
            Current->setData(Qt::UserRole + 1, true);
    }
    void VideoChapters::requestVisible()
    {
        if (!session_ || !isVisible() || network_ || !pending_.isEmpty())
            return;
        for (int I = qMax(0, row(itemAt(1, 1))); I < count() && visualItemRect(item(I)).top() < viewport()->height();
             ++I)
        {
            if (item(I)->data(Qt::UserRole + 2).toBool())
                continue;
            auto Token = NextImageToken();
            pending_[Token] = I;
            session_->RequestThumbnail(item(I)->data(Qt::UserRole).toLongLong(), QSize(80, 45) * devicePixelRatioF(),
                                       Token);
            break;
        }
    }
    void VideoChapters::resizeEvent(QResizeEvent *E)
    {
        QListWidget::resizeEvent(E);
        placeHeader();
    }
    void VideoChapters::placeHeader()
    {
        count_->parentWidget()->setGeometry(0, 0, width(), 32);
        const int W = count_->sizeHint().width();
        count_->setGeometry(16, 0, W, 32);
        hint_->setVisible(width() >= W + 40 + hint_->sizeHint().width());
        hint_->setGeometry(24 + W, 0, qMax(0, width() - W - 40), 32);
    }
    void VideoChapters::showEvent(QShowEvent *E)
    {
        QListWidget::showEvent(E);
        requestVisible();
    }
    void VideoChapters::scrollContentsBy(int Dx, int Dy)
    {
        QListWidget::scrollContentsBy(Dx, Dy);
        requestVisible();
    }
} // namespace hc::video
