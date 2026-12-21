#include "stdafx.h"
#include "queryCompleter.hpp"

/// 모듈
#include "core/searchText.hpp"
#include "resultModel.hpp"
#include "searchStyle.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QMouseEvent>
#include <QScreen>

namespace hc::search
{
    QueryCompleter::QueryCompleter(QWidget* Owner) : QWidget(Owner,Qt::ToolTip)
    {
        setObjectName("queryCompleter");
        setAccessibleName(tr("자동 완성"));
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
        qApp->installEventFilter(this);
    }

    QRect QueryCompleter::Place(QRect Screen, QRect Field, QSize Size, int Offset)
    {
        Size = Size.boundedTo(Screen.size());
        int X = Field.left() + Offset, Y = Field.bottom() + 3;
        if (Y + Size.height() > Screen.bottom()+1) Y = Field.top()-2-Size.height();
        return {{std::clamp(X,Screen.left(),Screen.right()+1-Size.width()),
                 std::clamp(Y,Screen.top(),Screen.bottom()+1-Size.height())},Size};
    }

    void QueryCompleter::Present(const QWidget* Field, const Suggestions& List, int Offset, bool Refresh)
    {
        if (List.items_.empty()) { hide(); return; }
        const QRect Anchor(Field->mapToGlobal(QPoint{}),Field->size());
        const auto* Monitor = QGuiApplication::screenAt(Anchor.topLeft());
        const auto Screen = (Monitor ? Monitor : Field->screen())->availableGeometry();
        const int Width = std::min(600,Screen.width());
        const int Right = Width - 17;
        int Y = 5;
        QString Group;
        const auto Previous = Refresh ? items_.value(current_).label_ : QString{};
        current_ = 0;
        rows_.clear();
        items_.clear();
        const QFontMetrics Regular(face(this,14)), Strong(face(this,14,true));
        for (const auto& Item : List.items_) {
            Row Cell;
            if (Group != Item.group_) {
                Group = Item.group_;
                Cell.heading_ = QRect(1,Y,Width-2,24);
                Y += 24;
            }
            if (Y + 32 + 29 > Screen.height()) {
                if (!Cell.heading_.isEmpty()) Y -= 24;
                break;
            }
            Cell.line_ = QRect(1,Y,Width-2,32);
            Cell.badge_ = QRect(17,Y+7,40,18);
            const bool Folder = Item.badge_ == text::Folder;
            const bool Extension = Item.group_ == text::Extensions;
            if (Folder || Extension || !Item.jumpPath_.isEmpty()) {
                Cell.icon_ = QRect(65,Y+8,16,16);
                const auto Ext = Extension ? Item.label_.section(':',-1).section(';',-1).section(',',-1)
                    : QFileInfo(Item.jumpPath_).suffix();
                Cell.image_ = ShellIcon(Ext,Folder,16);
            }
            const int X = Cell.icon_.isEmpty() ? 65 : 89;
            Cell.label_ = QRect(X,Y+6,std::min(300,Right-X),20);
            const auto Match = Item.highlight_;
            Cell.highlight_ = QRect(X+Regular.horizontalAdvance(Item.label_.left(Match.start_)),Y+6,
                Strong.horizontalAdvance(Item.label_.mid(Match.start_,Match.length_)),20);
            if (Previous == Item.label_) current_ = int(items_.size());
            rows_.append(Cell);
            items_.append(Item);
            Y += 32;
        }
        if (items_.empty()) { hide(); return; }
        setGeometry(Place(Screen,Anchor,{Width,Y+29},Offset));
        show();
        update();
    }

    void QueryCompleter::SetCount(qsizetype Item, const QString& Value)
    {
        if (Item < 0 || Item >= rows_.size()) return;
        rows_[Item].count_ = Value;
        update(rows_[Item].line_);
    }

    void QueryCompleter::paintEvent(QPaintEvent*)
    {
        QPainter P(this);
        const auto& C = themeColorsFor(this);
        frame(P,rect(),C[T::Surface],C[T::Line],8);
        const auto Small = face(this,12);
        const auto Normal = face(this,14);
        const auto Strong = face(this,14,true);
        const int Right = width()-17;
        for (qsizetype I = 0; I < items_.size(); ++I) {
            const auto& Item = items_[I];
            const auto& R = rows_[I];
            P.setPen(C[T::Fg3]);
            if (!R.heading_.isEmpty()) {
                P.setFont(face(this,12,true));
                P.drawText(R.heading_.adjusted(16,4,-16,0),Qt::AlignVCenter,Item.group_);
            }
            if (current_ == I) P.fillRect(R.line_,C[T::AccentSoft]);
            frame(P,R.badge_,Qt::NoBrush,C[T::Line],4);
            P.setFont(Small);
            P.drawText(R.badge_,Qt::AlignCenter,Item.badge_);
            if (!R.icon_.isEmpty()) R.image_.paint(&P,R.icon_);
            P.drawText(R.line_.adjusted(0,0,-16,0),Qt::AlignVCenter | Qt::AlignRight,R.count_);
            const int End = Right - std::max(40,P.fontMetrics().horizontalAdvance(R.count_)) - 8;
            int X = R.label_.left();
            const auto Part = [&](const QString& Text, bool Highlight) {
                const int Left = R.label_.right()+1-X;
                if (Text.isEmpty() || Left <= 0) return;
                P.setFont(Highlight ? Strong : Normal);
                P.setPen(C[Item.disabled_ ? T::Fg3 : Highlight ? T::AccentFg : T::Fg]);
                const auto Shown = P.fontMetrics().elidedText(Text,Qt::ElideRight,Left);
                P.drawText(QRect(X,R.label_.top(),Left,20),Qt::AlignVCenter,Shown);
                X += Text == Shown ? P.fontMetrics().horizontalAdvance(Text) : Left;
            };
            const auto Match = Item.highlight_;
            Part(Item.label_.left(Match.start_),false);
            Part(Item.label_.mid(Match.start_,Match.length_),true);
            Part(Item.label_.mid(Match.End()),false);
            P.setFont(Small);
            P.setPen(C[T::Fg2]);
            X += 8;
            if (End > X) P.drawText(QRect(X,R.line_.top(),End-X,32),Qt::AlignVCenter,
                P.fontMetrics().elidedText(Item.description_,Qt::ElideRight,End-X));
        }
        const QRect Footer(1,height()-25,width()-2,24);
        QPainterPath Clip;
        Clip.addRoundedRect(QRectF(rect().adjusted(1,1,-1,-1)),7,7);
        P.setClipPath(Clip);
        P.fillRect(Footer,C[T::Alt]);
        P.fillRect(Footer.x(),Footer.y(),Footer.width(),1,C[T::Grid]);
        P.setFont(Small);
        P.setPen(C[T::Fg3]);
        int X = 17;
        for (const auto& Label : {tr("↑↓ 고르기"),tr("Tab 완성"),tr("Enter 검색"),tr("Esc 닫기")}) {
            P.drawText(QRect(X,Footer.y()+1,Right-X,23),Qt::AlignVCenter,Label);
            X += P.fontMetrics().horizontalAdvance(Label)+16;
        }
        const auto Keys = property("keys").toJsonObject();
        const auto Complete = Keys["complete"].toString("Ctrl+Space");
        const auto Recent = Keys["recent"].toString("Alt+Down").replace("Down","↓");
        QStringList Help;
        if (!Complete.isEmpty()) Help << tr("%1 열기").arg(Complete);
        if (!Recent.isEmpty()) Help << tr("%1 최근").arg(Recent);
        P.drawText(Footer.adjusted(16,1,-16,0),Qt::AlignVCenter | Qt::AlignRight,
            P.fontMetrics().elidedText(Help.join(" · "),Qt::ElideRight,std::max(0,width()-X-16)));
    }

    int QueryCompleter::hit(QPoint Pos) const
    {
        for (int I = 0; I < rows_.size(); ++I) if (rows_[I].line_.contains(Pos)) return I;
        return -1;
    }

    void QueryCompleter::choose(int Index)
    {
        if (Index >= 0 && Index < items_.size() && !items_[Index].disabled_) emit chosen(Index);
    }

    void QueryCompleter::mousePressEvent(QMouseEvent* Event)
    {
        if (Event->button() == Qt::LeftButton) choose(hit(Event->pos()));
    }

    void QueryCompleter::mouseMoveEvent(QMouseEvent* Event)
    {
        const int Index = hit(Event->pos());
        if (Index >= 0 && !items_[Index].disabled_) { current_ = Index; update(); }
    }

    bool QueryCompleter::eventFilter(QObject* Target, QEvent* Event)
    {
        if (!isVisible()) return false;
        if ((Event->type() == QEvent::MouseButtonPress && Target != this
                && !geometry().contains(static_cast<QMouseEvent*>(Event)->globalPosition().toPoint()))
            || (Target == parentWidget() && (Event->type() == QEvent::WindowDeactivate
                || Event->type() == QEvent::Move || Event->type() == QEvent::Resize))) emit dismissed();
        return false;
    }

    bool QueryCompleter::Navigate(QKeyEvent* Event)
    {
        if (!isVisible() || Event->modifiers() != Qt::NoModifier) return false;
        switch (Event->key()) {
        case Qt::Key_Escape: emit dismissed(); break;
        case Qt::Key_Down: case Qt::Key_Up: {
            const int N = int(items_.size());
            current_ = (current_ + (Event->key() == Qt::Key_Down ? 1 : N-1)) % N;
            update();
            break;
        }
        case Qt::Key_Tab: case Qt::Key_Enter: case Qt::Key_Return: choose(current_); break;
        default: return false;
        }
        return true;
    }
}
