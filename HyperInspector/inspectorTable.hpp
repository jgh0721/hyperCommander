#pragma once

#include <QHeaderView>
#include <QScrollBar>
#include <QTreeWidget>
#include <QJsonObject>
#include <QJsonArray>
#include <QTimer>

namespace hc::inspector
{
    class InspectorTable final : public QTreeWidget
    {
    public:
        explicit InspectorTable(const QStringList& Labels)
        {
            setHeaderLabels(Labels);
            setAlternatingRowColors(true);
            setUniformRowHeights(true);
            setTextElideMode(Qt::ElideMiddle);
            setSelectionBehavior(QAbstractItemView::SelectRows);
            setRootIsDecorated(false);
            setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
            header()->setStretchLastSection(false);
            header()->setResizeContentsPrecision(300);
            auto Schedule=[this]{scheduleFit();};
            connect(model(),&QAbstractItemModel::rowsInserted,this,Schedule);
            connect(model(),&QAbstractItemModel::modelReset,this,Schedule);
            connect(model(),&QAbstractItemModel::dataChanged,this,Schedule);
            connect(this,&QTreeWidget::itemExpanded,this,Schedule);
            connect(this,&QTreeWidget::itemCollapsed,this,Schedule);
        }

        void UpdateProperties(const QJsonArray& Values,const QString& Query)
        {
            const int Scroll=verticalScrollBar()->value();
            const int Horizontal=horizontalScrollBar()->value();
            auto* Top=itemAt(QPoint(1,0));
            const int Offset=Top?visualItemRect(Top).top():0;
            auto* Selected=currentItem();
            const auto TopKey=identity(Top),SelectedKey=identity(Selected);
            const bool Rebuild=!sameRows(Values);
            QSet<QString> Closed;
            if (Rebuild) {
                for (int I=0;I<topLevelItemCount();++I) {
                    auto* Heading=topLevelItem(I);
                    if (!Heading->isExpanded()) Closed.insert(Heading->text(0));
                }
                Top=nullptr;
                Selected=nullptr;
                rows_.clear();
                clear();
            }

            QHash<QString,QTreeWidgetItem*> Groups;
            for (qsizetype I=0;I<Values.size();++I) {
                const auto M=Values.at(I).toObject();
                const auto Group=M["group"].toString();
                if (Rebuild) {
                    auto*& Heading=Groups[Group];
                    if (!Heading) {
                        Heading=new QTreeWidgetItem(this,QStringList{Group});
                        Heading->setFirstColumnSpanned(true);
                        Heading->setBackground(0,palette().alternateBase());
                        Heading->setExpanded(!Closed.contains(Group));
                        if (identity(Heading)==TopKey) Top=Heading;
                        if (identity(Heading)==SelectedKey) Selected=Heading;
                    }
                    rows_.append(new QTreeWidgetItem(Heading));
                }
                auto* Row=rows_.at(I);
                if (!Rebuild && Row->data(0,Qt::UserRole).toJsonObject()==M) continue;
                updateRow(Row,M);
                if (Rebuild && identity(Row)==TopKey) Top=Row;
                if (Rebuild && identity(Row)==SelectedKey) Selected=Row;
            }
            if (Rebuild && Selected) setCurrentItem(Selected);
            if (!Query.isEmpty()) Filter(this,Query);
            if (Rebuild || !Query.isEmpty()) {
                doItemsLayout();
                if (Top && !Top->isHidden() && visualItemRect(Top).isValid())
                    verticalScrollBar()->setValue(verticalScrollBar()->value()+visualItemRect(Top).top()-Offset);
                else verticalScrollBar()->setValue(Scroll);
                horizontalScrollBar()->setValue(Horizontal);
            }
        }

        static void Filter(QTreeWidget* Tree,const QString& Query)
        {
            for (QTreeWidgetItemIterator It(Tree);*It;++It) {
                auto* Item=*It;
                bool Match=Query.isEmpty();
                for (int I=0;I<Item->columnCount();++I) Match |= Item->text(I).contains(Query,Qt::CaseInsensitive);
                if (Item->isHidden()==Match) Item->setHidden(!Match);
                if (Match && !Query.isEmpty()) for (auto* P=Item->parent();P;P=P->parent()) {
                    P->setHidden(false); P->setExpanded(true);
                }
            }
        }

    protected:
        void resizeEvent(QResizeEvent* Event) override
        {
            QTreeWidget::resizeEvent(Event);
            scheduleFit();
        }

    private:
        QList<QTreeWidgetItem*> rows_;
        bool pending_=false;

        static QPair<QString,QString> identity(const QTreeWidgetItem* Item)
        {
            if (!Item) return {};
            return {Item->parent()?Item->parent()->text(0):QString(),Item->text(0)};
        }
        bool sameRows(const QJsonArray& Values) const
        {
            if (Values.size()!=rows_.size()) return false;
            for (qsizetype I=0;I<Values.size();++I) {
                const auto M=Values.at(I).toObject();
                const auto* Row=rows_.at(I);
                if (Row->text(0)!=M["key"].toString() || Row->parent()->text(0)!=M["group"].toString()) return false;
            }
            return true;
        }
        void updateRow(QTreeWidgetItem* Row,const QJsonObject& M)
        {
            Row->setData(0,Qt::UserRole,M);
            Row->setText(0,M["key"].toString());
            Row->setText(2,M["source"].toString());
            const auto Choices=M["choices"].toArray();
            auto Value=M["value"].toString();
            if (!Choices.isEmpty()) Value=Choices.at(Value.toInt()).toString(Value);
            if (Row->text(0)=="DecorationRole" && Value.startsWith("png:")) {
                QPixmap Icon;
                Icon.loadFromData(QByteArray::fromBase64(Value.mid(4).toLatin1()),"PNG");
                Row->setIcon(1,QIcon(Icon));
                Value.clear();
            } else if (!Row->icon(1).isNull()) Row->setIcon(1,{});
            Row->setText(1,Value);
            Row->setForeground(1,M["edit"].toBool()?palette().highlight():QBrush());
            for (int I=0;I<3;++I) Row->setToolTip(I,Row->text(I).toHtmlEscaped());
        }
        void scheduleFit()
        {
            if (pending_) return;
            pending_=true;
            QTimer::singleShot(0,this,[this] {
                pending_=false;
                if (!isVisible() || !columnCount()) return;
                const int Count=columnCount();
                const int Space=viewport()->width();
                const int Min=qMax(header()->minimumSectionSize(),fontMetrics().horizontalAdvance("000000"));
                // Reserve a readable minimum for every column, then share the
                // remaining width in proportion to the text that needs it.
                QList<int> Need;
                int Total=0;
                for (int I=0;I<Count;++I) {
                    const int Hint=qMax(header()->sectionSizeHint(I),sizeHintForColumn(I));
                    Need.append(qBound(0,Hint-Min,Space/2));
                    Total+=Need.last();
                }
                int Extra=qMax(0,Space-Count*Min);
                for (int I=0;I<Count;++I) {
                    const int Share=Extra>=Total?Need[I]+(Extra-Total)/(Count-I):int(qint64(Extra)*Need[I]/Total);
                    if (columnWidth(I)!=Min+Share) setColumnWidth(I,Min+Share);
                    Extra-=Share;
                    Total-=Need[I];
                }
            });
        }
    };
}
