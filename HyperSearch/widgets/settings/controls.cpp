#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "../searchStyle.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHeaderView>
#include <QLineEdit>
#include <QScrollBar>
#include <QStyledItemDelegate>

namespace hc::search::settingsUi
{
    QWidget* Card(QWidget* Parent,QString Name,QString Title,QRect Area,int Height)
    {
        auto* Box = new Strip(Parent,Name,0,[Height](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Win]);
            frame(P,R,C[T::Surface],C[T::Line],8);
            QLinearGradient Brush(0,1,0,Height);
            Brush.setColorAt(0,C[T::Head]);
            Brush.setColorAt(1,C[T::Alt]);
            P.setClipRect(1,1,R.width()-2,Height);
            frame(P,R,Brush,Qt::transparent,8);
            P.fillRect(1,Height,R.width()-2,1,C[T::Line]);
        });
        Box->setGeometry(Area);
        Box->setProperty("card",true);
        auto* Heading = Label(Box,Title,{17,1,Area.width()-34,Height});
        Heading->setObjectName(Name+".title");
        Heading->setFont(face(Box,15,true));
        Box->setAccessibleName(Title);
        return Box;
    }

    QLabel* Label(QWidget* Parent,QString Text,QRect Area,int Size,T Ink)
    {
        auto* L = new QLabel(Parent);
        L->setProperty("ink",int(Ink));
        L->setTextFormat(Qt::PlainText);
        L->setText(Text);
        setFace(L,Size);
        L->setGeometry(Area);
        L->setWordWrap(Area.height() >= (Size == 12 ? 32 : 40));
        L->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        L->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto Palette = L->palette();
        Palette.setColor(QPalette::WindowText,themeColorsFor(Parent)[Ink]);
        L->setPalette(Palette);
        L->setToolTip(Text);
        return L;
    }

    void Field(QWidget* Parent,int Y,QString Text)
    {
        auto* L = Label(Parent,Text,{17,Y+6,160,20},15,T::Fg2);
        L->setObjectName(Parent->objectName()+".label"+QString::number(Y));
    }

    BarButton* Button(QWidget* Parent,QString Name,QString Text,QRect Area,BarButton::Kind Look)
    {
        auto* B = new BarButton(Parent,Name,Text,Area.width(),Area.height(),Look);
        B->move(Area.topLeft());
        B->setAccessibleName(Text);
        return B;
    }

    QComboBox* Combo(QWidget* Parent,QString Name,QRect Area,const QList<QPair<QString,QString>>& Items,const QString& Value)
    {
        auto* Box = new QComboBox(Parent);
        Box->setObjectName(Name);
        Box->setGeometry(Area);
        setFace(Box,15);
        for (const auto& [Key,Caption] : Items) Box->addItem(Caption,Key);
        Box->setCurrentIndex(std::max(0,Box->findData(Value)));
        Box->setToolTip(Box->currentText());
        QObject::connect(Box,&QComboBox::currentTextChanged,Box,&QWidget::setToolTip);
        return Box;
    }

    QLineEdit* Find(QWidget* Parent,QString Name,QString Placeholder,QRect Area)
    {
        auto* Edit = new fm::ui::SearchField(Parent);
        Edit->setObjectName(Name);
        Edit->setPlaceholderText(Placeholder);
        Edit->setAccessibleName(Placeholder);
        setFace(Edit,15);
        Edit->setGeometry(Area);
        return Edit;
    }

    class RowDelegate final : public QStyledItemDelegate
    {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        void paint(QPainter* P,const QStyleOptionViewItem& O,const QModelIndex& Index) const override
        {
            const auto& C = themeColorsFor(O.widget);
            const auto R = O.rect;
            P->fillRect(R,O.state.testFlag(QStyle::State_Selected) ? C[T::AccentSoft] : C[T::Surface]);
            P->fillRect(R.right(),R.top(),1,R.height(),C[T::Grid]);
            P->fillRect(R.left(),R.bottom(),R.width(),1,C[T::Grid]);
            auto Font = face(O.widget,14);
            if (O.widget && O.widget->objectName()=="savedTable" && Index.column()==1) {
                Font = searchMono();
                Font.setPixelSize(Font.pixelSize()+1);
            }
            if (Index.data(Qt::FontRole).isValid()) Font = qvariant_cast<QFont>(Index.data(Qt::FontRole));
            P->setFont(Font);
            P->setPen(C[T(Index.data(Qt::UserRole).toInt())]);
            P->drawText(R.adjusted(12,0,-10,0),Qt::AlignVCenter | Index.data(Qt::TextAlignmentRole).toInt(),
                P->fontMetrics().elidedText(Index.data().toString(),Qt::ElideRight,R.width()-22));
        }
    };

    QTableWidget* Table(QWidget* Parent,QString Name,QRect Area,QStringList Titles,QList<int> Widths)
    {
        auto* Grid = new QTableWidget(0,Titles.size(),Parent);
        Grid->setObjectName(Name);
        Grid->setGeometry(Area);
        setFace(Grid,14);
        Grid->setSelectionBehavior(QAbstractItemView::SelectRows);
        Grid->setSelectionMode(QAbstractItemView::SingleSelection);
        Grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
        Grid->setShowGrid(false);
        Grid->setItemDelegate(new RowDelegate(Grid));
        Grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        Grid->setHorizontalHeaderLabels(Titles);
        auto* Header = Grid->horizontalHeader();
        Header->setSectionResizeMode(QHeaderView::Fixed);
        Header->setFixedHeight(32);
        Header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        Header->setStretchLastSection(true);
        Header->setHighlightSections(false);
        Grid->verticalHeader()->hide();
        Grid->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        Grid->verticalHeader()->setMinimumSectionSize(1);
        Grid->verticalHeader()->setDefaultSectionSize(32);
        for (int I=0;I<Widths.size();++I) Grid->setColumnWidth(I,Widths[I]);
        return Grid;
    }

    void Cell(QTableWidget* Table,int Row,int Column,QString Value,T Ink)
    {
        auto* Item = new QTableWidgetItem(Value);
        Item->setData(Qt::UserRole,int(Ink));
        Item->setToolTip(Value);
        Table->setItem(Row,Column,Item);
    }

    QCheckBox* Tick(QTableWidget* Grid,int Row,bool Enabled,bool Checked,QString Name)
    {
        auto* Holder = new QWidget;
        auto* Box = new QCheckBox(Holder);
        Box->setObjectName(Name);
        Box->setAccessibleName(Name);
        Box->setGeometry(12,6,20,20);
        Box->setEnabled(Enabled);
        Box->setChecked(Checked);
        Grid->setCellWidget(Row,0,Holder);
        Cell(Grid,Row,0,{});
        return Box;
    }

    QButtonGroup* Segments(QWidget* Parent,QString Id,QRect Area,QStringList Titles,int Selected,int CellWidth)
    {
        auto* Base = new Strip(Parent,Id,Area.height(),[](QPainter& P,const Colors& C,QRect R){
            P.fillRect(R,C[T::Surface]);
            QLinearGradient Wash(0,0,0,R.height());
            Wash.setColorAt(0,C[T::Surface]);
            Wash.setColorAt(1,C[T::Foot]);
            frame(P,R,Wash,C[T::BtnLine]);
        });
        Base->setGeometry(Area);
        auto* Group = new QButtonGroup(Base);
        const int Width = CellWidth ? CellWidth : (Area.width()-2)/Titles.size();
        for (int I=0;I<Titles.size();++I) {
            auto* B = Button(Base,Id+QString::number(I),Titles[I],{1+Width*I,1,Width,30},BarButton::Segment);
            B->setCheckable(true);
            B->setChecked(I==Selected);
            B->setProperty("divide",I+1<Titles.size());
            Group->addButton(B,I);
        }
        return Group;
    }

    QString PrettyKey(QString Key)
    {
        return Key.replace("Down","↓").replace("Return","Enter");
    }

    QWidget* Chips(QWidget* Parent,const QStringList& Keys)
    {
        class KeyCaps final : public QWidget {
        public:
            KeyCaps(QWidget* Parent,QStringList Values) : QWidget(Parent), keys_(std::move(Values))
            {
                setAttribute(Qt::WA_TransparentForMouseEvents);
                setAccessibleName(keys_.join(" "));
                setToolTip(accessibleName());
            }
            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                int X = 12;
                for (const auto& Key : keys_) {
                    if (Key.isEmpty()) continue;
                    const auto Size = fm::ui::keyCapSize(Key);
                    fm::ui::paintKeyCap(&P,QRect(X,(height()-Size.height())/2,Size.width(),Size.height()),Key,themeColorsFor(this));
                    X += Size.width()+6;
                }
            }
        private:
            QStringList keys_;
        };
        return new KeyCaps(Parent,Keys);
    }
}
