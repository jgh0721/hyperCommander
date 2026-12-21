#include "stdafx.h"
#include "refineBar.hpp"

/// 모듈
#include "searchStyle.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QKeyEvent>

namespace hc::search
{
    RefineBar::RefineBar(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("refineBar");
        setFixedHeight(48);
        edit_ = new SearchQueryEdit(this);
        edit_->setObjectName("refineInput");
        edit_->setAccessibleName(tr("결과 안에서 찾을 말"));
        edit_->setPlaceholderText({});
        edit_->setAccessibleDescription(tr("더 좁힐 말 — Enter 단계 추가 · Backspace 단계 빼기"));
        connect(edit_,&SearchQueryEdit::composing,this,[this] { update(); });
        setFace(edit_,15);
        edit_->installEventFilter(this);
        auto* Close = new BarButton(this,"endRefine",{},24,24,BarButton::Flat);
        Close->glyph_ = G::Close;
        Close->setToolTip(tr("결과 안에서 찾기 끝내기 (Esc)"));
        close_ = Close;
        fetch_ = new BarButton(this,"fetchAll",tr("끝까지 받기"),100,24);
        connect(fetch_,&QAbstractButton::clicked,this,&RefineBar::fetch);
        connect(Close,&QAbstractButton::clicked,this,&RefineBar::Toggle);
        connect(edit_,&SearchQueryEdit::committed,this,[this] { stack_.Edit(edit_->text()); emit changed(); });
        connect(edit_,&QLineEdit::returnPressed,this,[this] { if (!edit_->Composing() && stack_.Push()) sync(); });
        hide();
    }

    void RefineBar::Toggle()
    {
        if (stack_.IsOpen()) stack_.Close();
        else stack_.Open();
        setVisible(stack_.IsOpen());
        sync();
    }

    void RefineBar::sync()
    {
        edit_->setText(stack_.Editing());
        if (stack_.IsOpen()) edit_->setFocus();
        emit changed();
    }

    void RefineBar::Escape()
    {
        if (stack_.Editing().isEmpty()) Toggle();
        else { stack_.Edit({}); sync(); }
    }

    bool RefineBar::eventFilter(QObject* Target, QEvent* Event)
    {
        if (Target == edit_ && !edit_->Composing() && Event->type() == QEvent::KeyPress
            && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Backspace && stack_.Backspace()) {
            sync();
            return true;
        }
        return QWidget::eventFilter(Target,Event);
    }

    void RefineBar::Update(const QString& Query, const QList<qsizetype>& Counts, qsizetype Remaining,
        RefinePlan::Action Mode, bool Fetching, const QString& Error)
    {
        if (!stack_.IsOpen()) return;
        QStringList Labels = stack_.Steps();
        Labels.prepend(tr("전체 · ") + (Query.isEmpty() ? tr("모든 항목") : Query));
        crumbs_.clear();
        for (int I = 0; I < Labels.size(); ++I) {
            const auto Count = tr("%1개").arg(Counts.value(I));
            crumbs_.append({Labels[I],Count,{}});
            if (links_.size() <= I) {
                auto* Link = new QToolButton(this);
                Link->setObjectName("crumb"+QString::number(I));
                Link->setStyleSheet("border: 0; background: transparent");
                connect(Link,&QToolButton::clicked,this,[this,I] { stack_.ReturnTo(I); sync(); });
                links_.append(Link);
            }
            links_[I]->setAccessibleName(Labels[I]+' '+Count);
            links_[I]->setToolTip(Labels[I]);
        }
        remaining_ = stack_.Editing().trimmed().isEmpty() ? QString{} : tr("→ %1개").arg(Remaining);
        error_ = Error;
        edit_->setToolTip(Error);
        hint_ = Mode == RefinePlan::Action::Requery ? tr("색인기에 다시 묻습니다") :
            tr("받은 결과 안에서 거릅니다 · 색인기에 다시 묻지 않음");
        fetch_->setVisible(Fetching || Mode == RefinePlan::Action::FilterAndFetch);
        fetch_->setText(Fetching ? tr("받기 중지") : tr("끝까지 받기"));
        arrange();
    }

    void RefineBar::resizeEvent(QResizeEvent* Event)
    {
        QWidget::resizeEvent(Event);
        arrange();
    }

    void RefineBar::arrange()
    {
        close_->move(width()-32,8);
        fetch_->move(width()-140,8);
        int X = 112;
        const int Limit = width()-(!fetch_->isHidden() ? 150 : 48);
        int Free = std::max(80,Limit-X-425);
        for (auto& Crumb : crumbs_) Crumb.box_ = {};
        for (auto* Link : std::as_const(links_)) Link->hide();
        for (int I = int(crumbs_.size())-1; I >= 0; --I) {
            auto& Crumb = crumbs_[I];
            const auto Font = face(this,12,I == 0 || I == crumbs_.size()-1);
            const int Padding = I == 0 && crumbs_.size() > 1 ? 20 : 22;
            const int W = std::min(240,Padding+QFontMetrics(Font).horizontalAdvance(Crumb.title_)+QFontMetrics(Font).horizontalAdvance(Crumb.count_));
            if (Free < 65) break;
            Crumb.box_ = QRect(0,8,std::min(Free,W),24);
            Free -= Crumb.box_.width()+21;
        }
        for (int I = 0; I < crumbs_.size(); ++I) {
            auto& Box = crumbs_[I].box_;
            if (Box.isEmpty()) continue;
            Box.moveLeft(X);
            links_[I]->setGeometry(Box);
            links_[I]->show();
            X += Box.width()+(I == 0 || I == crumbs_.size()-1 ? 21 : 20);
        }
        edit_->setGeometry(X+17,5,std::min(360,Limit-X)-34,30);
        update();
    }

    void RefineBar::paintEvent(QPaintEvent*)
    {
        QPainter P(this);
        const auto& C = themeColorsFor(this);
        P.fillRect(rect(),C[T::Win]);
        P.fillRect(0,0,width(),40,C[T::Alt]);
        for (int Y : {0,39}) P.fillRect(0,Y,width(),1,C[T::Line]);
        paintGlyph(&P,G::Funnel,{16,12,16,16},C[T::Accent]);
        P.setFont(face(this,12,true));
        P.setPen(C[T::Fg]);
        P.drawText(QRect(40,0,72,40),Qt::AlignVCenter,tr("결과 안에서"));
        for (int I = 0; I < crumbs_.size(); ++I) {
            const auto& Cell = crumbs_[I];
            const bool Last = I == crumbs_.size()-1;
            const auto R = Cell.box_;
            if (R.isEmpty()) continue;
            frame(P,R,Last ? C[T::AccentSoft] : mix(C[T::Win],C[T::Fg],4),C[Last ? T::Accent : T::BtnLine],6);
            P.setFont(face(this,12,Last));
            const int W = P.fontMetrics().horizontalAdvance(Cell.count_);
            P.setPen(C[T::Fg]);
            P.drawText(R.adjusted(9,0,-10-W,0),Qt::AlignVCenter,P.fontMetrics().elidedText(Cell.title_,Qt::ElideRight,R.width()-19-W));
            P.setPen(C[T::Fg3]);
            P.drawText(R.adjusted(0,0,-9,0),Qt::AlignRight | Qt::AlignVCenter,Cell.count_);
            P.drawText(QRect(R.right()+1,8,21,24),Qt::AlignCenter,"›");
        }
        const auto R = edit_->geometry().adjusted(-17,-1,17,1);
        frame(P,R,C[T::Field],C[T::BtnLine]);
        if (edit_->text().isEmpty() && !edit_->Composing()) {
            P.setFont(edit_->font());
            P.setPen(C[T::Fg3]);
            P.drawText(edit_->geometry().adjusted(2,0,0,0),Qt::AlignVCenter | Qt::TextSingleLine,edit_->accessibleDescription());
        }
        if (edit_->hasFocus() || !error_.isEmpty()) P.fillRect(R.x()+4,34,R.width()-8,2,C[error_.isEmpty() ? T::Accent : T::Danger]);
        P.setFont(face(this,12));
        P.setPen(C[T::Fg3]);
        P.drawText(QRect(R.right()+9,0,64,40),Qt::AlignVCenter,remaining_);
        const int X = R.right()+76;
        const int W = width()-X-(fetch_->isHidden() ? 40 : 148);
        if (!error_.isEmpty()) P.setPen(C[T::Danger]);
        P.drawText(QRect(X,0,W,40),Qt::AlignRight | Qt::AlignVCenter,
            P.fontMetrics().elidedText(error_.isEmpty() ? hint_ : error_,Qt::ElideRight,W));
    }
}
