#include "stdafx.h"
#include "facetList.hpp"

/// 모듈
#include "searchStyle.hpp"

namespace hc::search
{
    class FacetList::Entry final : public QAbstractButton
    {
    public:
        Entry(const FacetGroup& Group, const FacetOption& Option, QWidget* Parent)
            : QAbstractButton(Parent), group_(Group.id_), id_(Option.id_), radio_(!Group.multi_)
        {
            setObjectName("facet."+group_+'.'+id_);
            setToolTip(Option.expression_.isEmpty() ? Option.label_ : Option.expression_);
            setText(Option.label_.simplified());
            setCheckable(true);
            setFixedHeight(32);
            setFocusPolicy(Qt::StrongFocus);
        }
        QString group_, id_, count_;
        bool radio_;
        void paintEvent(QPaintEvent*) override
        {
            const auto& C = themeColorsFor(this);
            QPainter P(this);
            P.fillRect(rect(),C[isChecked() || underMouse() ? T::Tint : T::Surface]);
            const QRect Box(16,8,16,16);
            frame(P,Box,C[isChecked() ? T::Accent : T::Field],C[isChecked() ? T::Accent : T::Fg3],radio_ ? 8 : 3);
            if (isChecked()) {
                if (radio_) {
                    P.setRenderHint(QPainter::Antialiasing);
                    P.setBrush(C[T::OnAccent]);
                    P.setPen(Qt::NoPen);
                    P.drawEllipse(Box.adjusted(5,5,-5,-5));
                } else paintGlyph(&P,G::Check,Box.adjusted(2,2,-2,-2),C[T::OnAccent]);
            }
            P.setFont(face(this,12));
            P.setPen(C[T::Fg3]);
            const auto Right = static_cast<FacetList*>(parentWidget())->right_;
            P.drawText(rect().adjusted(0,0,-Right,0),Qt::AlignRight | Qt::AlignVCenter,count_);
            const int Available = width()-64-P.fontMetrics().horizontalAdvance(count_);
            P.setFont(face(this,14));
            P.setPen(isEnabled() ? C[T::Fg] : QColor(C.isDark() ? 0x5f5f57 : 0xb9b8a6));
            P.drawText(QRect(40,0,Available,32),Qt::AlignVCenter,P.fontMetrics().elidedText(text(),Qt::ElideRight,Available));
            if (hasFocus()) { P.setPen(C[T::Focus]); P.setBrush(Qt::NoBrush); P.drawRect(rect().adjusted(1,1,-2,-2)); }
        }
    };

    FacetList::FacetList(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("facetList");
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0,4,0,12);
        Layout->setSpacing(0);
        summary_ = new Strip(this,"facetSummary",32,[this](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            P.setFont(face(this,12));
            P.setPen(C[T::Fg3]);
            P.drawText(R.adjusted(16,0,0,0),Qt::AlignVCenter,summary_->accessibleName());
        });
        Layout->addWidget(summary_);
        auto* Line = static_cast<Strip*>(summary_)->Row(16,8);
        Line->addStretch();
        clear_ = new BarButton(summary_,"clearFilters",tr("모두 지우기"),82,24,BarButton::Flat);
        static_cast<BarButton*>(clear_)->textColor_ = T::Fg3;
        Line->addWidget(clear_);
        connect(clear_,&QAbstractButton::clicked,this,&FacetList::cleared);
    }

    void FacetList::SetGrip(int Width)
    {
        // 자동 숨김 창의 오른쪽 크기 조절 영역도 행의 오른쪽 여백에 포함한다.
        const int Right = std::max(8,16-Width);
        if (right_ == Right) return;
        right_ = Right;
        summary_->layout()->setContentsMargins(16,0,right_-8,0);
        update();
    }

    void FacetList::SetGroups(const Facets& Groups)
    {
        auto* Layout = static_cast<QVBoxLayout*>(layout());
        entries_.clear();
        while (Layout->count() > 1) {
            auto* Item = Layout->takeAt(1);
            delete Item->widget();
            delete Item;
        }
        for (const auto& Group : Groups) {
            if (!Group.enabled_) continue;
            auto* Header = new Strip(this,"group."+Group.id_,32,[this,Group](QPainter& P,const Colors& C,QRect R) {
                P.fillRect(R,C[T::Surface]);
                P.setFont(face(this,12,true));
                P.setPen(C[T::Fg3]);
                P.drawText(R.adjusted(16,8,-right_,0),Qt::AlignVCenter,Group.title_);
                if (Group.key_.isEmpty()) return;
                P.setFont(searchMono());
                P.drawText(R.adjusted(16,8,-right_,0),Qt::AlignVCenter | Qt::AlignRight,Group.key_+':');
            });
            Layout->addWidget(Header);
            for (const auto& Option : Group.options_) {
                if (!Option.enabled_) continue;
                auto* Button = new Entry(Group,Option,this);
                entries_ << Button;
                Layout->addWidget(Button);
                connect(Button,&Entry::clicked,this,[this,Button] { emit toggled(Button->group_,Button->id_); });
            }
        }
        Layout->addStretch();
        setMinimumHeight(16+32*(Layout->count()-1));
    }

    void FacetList::Update(const FacetCounts& Counts, const Selection& Selected)
    {
        qsizetype N = 0;
        for (const auto& Values : Selected) N += Values.size();
        summary_->setAccessibleName(N ? tr("조건 %1개").arg(N) : tr("조건 없음"));
        summary_->update();
        clear_->setEnabled(N != 0);
        for (auto* Button : std::as_const(entries_)) {
            Button->count_ = Counts.Display(Button->group_,Button->id_);
            Button->setChecked(Selected.value(Button->group_).contains(Button->id_));
            Button->setEnabled(Button->isChecked() || Counts.counts_.value(Button->group_).value(Button->id_));
            Button->setAccessibleName(Button->text()+' '+Button->count_);
            Button->update();
        }
    }
}
