#include "stdafx.h"
#include "resultDelegate.hpp"

/// 모듈
#include "searchStyle.hpp"
#include "core/searchText.hpp"

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"

/// 외부 라이브러리
#include <fmfilelist/FileRoles.h>

namespace hc::search
{
    ResultDelegate::ResultDelegate(QWidget* View, ResultModel* Model)
        : QStyledItemDelegate(View), view_(View), model_(Model)
    {
        for (const auto& Entry : defaults::DefaultFileGroups()) {
            const auto Group = Entry.toObject();
            const auto Ink = [&](const char* Mode) { return QColor(Group[Mode].toObject()["foreground"].toString()); };
            const QPair<QColor,QColor> Pair{Ink("light"),Ink("dark")};
            if (!Pair.first.isValid()) continue;
            if (Group["id"] == "default.folder") colors_["/"] = Pair;
            for (const auto& Rule : Group["conditions"].toArray()) {
                const auto Condition = Rule.toObject();
                if (Condition["type"] == "extension")
                    for (const auto& Ext : Condition["value"].toString().split(',')) colors_[Ext] = Pair;
            }
        }
    }

    void ResultDelegate::snippet(QPainter& P, QRect Area, int Row) const
    {
        const auto Cell = model_->Snippet(Row);
        if (Cell.text_.isEmpty()) return;
        const auto& C = themeColorsFor(view_);
        P.setPen(C[Cell.hits_ ? T::Fg2 : T::Fg3]);
        if (Cell.hits_) {
            P.save();
            const auto Label = text::Hits.arg(Cell.hits_);
            auto Font = name_;
            Font.setPixelSize(12);
            P.setFont(Font);
            const int W = std::max(32,P.fontMetrics().horizontalAdvance(Label)+14);
            const QRect Badge(Area.left(),Area.y()+(Area.height()-18)/2+int(!two_),W,18);
            frame(P,Badge,C[T::Alt],C[T::Line],8);
            P.drawText(Badge,Qt::AlignCenter,Label);
            P.restore();
            Area.adjust(W+6,0,0,0);
        }
        text(P,Area,Cell.text_,false,&Cell);
    }

    void ResultDelegate::text(QPainter& P, QRect Area, QString Value, bool Folder, const index::SnippetRow* Snippet) const
    {
        if (Area.width() < 1) return;
        const QFontMetricsF Metrics(P.font());
        Value = Metrics.elidedText(Value,Qt::ElideRight,Area.width());
        if (highlight_) {
            const auto& Colors = themeColorsFor(view_);
            auto Ink = Colors[Colors.isDark() ? T::Warn : T::Shield];
            Ink.setAlphaF(.42);
            P.save();
            P.setPen(Qt::NoPen);
            P.setBrush(Ink);
            P.setRenderHint(QPainter::Antialiasing);
            QList<Range> Hits;
            if (!Snippet) Hits = model_->Matches(Value,Folder);
            else if (Snippet->hits_) {
                // 시안처럼 문구 전체의 배경을 열 경계에서 자르고 그 위에 말줄임한 글자를 그린다.
                Hits.append({Snippet->start_,Snippet->length_});
            }
            for (const auto& Hit : Hits) {
                const auto& Source = Snippet ? Snippet->text_ : Value;
                const auto X = Metrics.horizontalAdvance(Source.left(Hit.start_));
                const auto W = Metrics.horizontalAdvance(Source.left(Hit.End())) - X;
                const auto H = Snippet && two_ ? 14 :
                    std::min(Area.height(),std::max(16,P.font().pixelSize() + (P.font().pixelSize() >= 20 ? 3 : 5)));
                const int Top = Area.y()+(Area.height()-H)/2-int(Snippet && !two_);
                P.drawRoundedRect(QRectF(Area.x()+X,Top,W,H),2,2);
            }
            P.restore();
        }
        P.drawText(Area,Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,Value);
    }

    void ResultDelegate::paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Slot) const
    {
        using namespace fm::filelist;
        const auto& C = themeColorsFor(view_);
        const int Column = order_.value(Slot.column(),Slot.column());
        const auto Cell = Slot.siblingAtColumn(Column);
        const auto R = Option.rect;
        auto& P = *Painter;
        P.save();
        P.setClipRect(R,Qt::IntersectClip);
        P.fillRect(R,C[T::Surface]);
        if (dim_ || lost_.contains(model_->Source(Cell.row()))) P.setOpacity(.45);
        if (selection_.contains(Cell.row())) P.fillRect(R,C[T::AccentSoft]);
        const auto First = Cell.siblingAtColumn(0);
        const auto Value = Cell.data().toString();
        const auto Ext = First.data(IsDirRole).toBool() ? "/" : QFileInfo(First.data().toString()).suffix().toLower();
        const auto Pair = colors_.value(Ext);
        const auto Ink = C.isDark() ? Pair.second : Pair.first;
        const bool Aux = Column == ResultModel::Path || Column == ResultModel::Attributes;
        P.setPen(Aux ? C[T::Fg2] : Column != ResultModel::Pc && Ink.isValid() ? Ink : C[T::Fg]);
        auto Area = R.adjusted(8,0,-8,0);
        if (Column == ResultModel::Name) {
            const auto Icon = ResultDelegate::Icon(R,two_);
            const auto Image = Cell.data(two_ ? ShellIcon48Role : ShellIcon24Role).value<QIcon>();
            P.drawPixmap(Icon,Image.pixmap(Icon.size(),P.device()->devicePixelRatioF()));
            Area.setLeft(TextLeft(Icon,two_));
            P.setFont(name_);
            if (two_) {
                const int H = std::max(24,name_.pixelSize()+3);
                Area.setTop(R.y()+(R.height()-H-16)/2);
                Area.setHeight(H);
            }
            text(P,two_ && model_->Content() ? Area.translated(0,-2) : Area,Value,false);
            if (two_) {
                auto Font = name_;
                Font.setPixelSize(12);
                P.setFont(Font);
                P.setPen(C[T::Fg2]);
                Area.moveTop(Area.bottom()+1);
                Area.setHeight(16);
                if (model_->Content()) snippet(P,Area.adjusted(0,-3,0,-1),Cell.row());
                else text(P,Area,Cell.data(SecondLineRole).toString(),true);
            }
        } else {
            P.setFont(Column == ResultModel::Attributes ? mono_ : meta_);
            if (Column == ResultModel::Path && model_->Content()) snippet(P,Area,Cell.row());
            else if (Column == ResultModel::Path) text(P,Area,Value,true);
            else {
                const auto Align = Column == ResultModel::Size ? Qt::AlignRight : Column == ResultModel::Pc ? Qt::AlignLeft : Qt::AlignHCenter;
                P.drawText(Area,Align | Qt::AlignVCenter,P.fontMetrics().elidedText(Value,Qt::ElideRight,Area.width()));
            }
        }
        if (current_ == Cell.row()) {
            const auto Line = C[T::Focus];
            P.fillRect(R.x(),R.y(),R.width(),2,Line);
            P.fillRect(R.x(),R.bottom()-1,R.width(),2,Line);
            if (!Column) P.fillRect(R.x(),R.y()+2,2,R.height()-4,Line);
            if (Column == last_) P.fillRect(R.right()-1,R.y()+2,2,R.height()-4,Line);
        }
        P.restore();
    }
}
