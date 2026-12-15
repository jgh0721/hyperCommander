#pragma once
#include <QWidget>
#include <QPersistentModelIndex>
#include <QColor>
#include <QFont>
#include <QVariantMap>
#include <functional>
#include <QElapsedTimer>
#include <QPainter>
#include <QPointer>

namespace hc::inspector
{
    // Lives on the UI thread. Only the product adapter knows Qtitan types.
    class GridAdapter final : public QObject
    {
    public:
        explicit GridAdapter(QWidget* Owner) : QObject(Owner) {}
        static GridAdapter* Find(QWidget* W)
        {
            for (; W; W=W->parentWidget()) {
                for (auto* Child : W->children())
                    if (auto* Adapter=dynamic_cast<GridAdapter*>(Child)) return Adapter;
            }
            return nullptr;
        }

        struct Control {
            QString group_;
            std::function<QVariant()> read_;
            std::function<void(QVariant)> write_;
            int min_,max_;
            QStringList choices_;
        };
        QMap<QString,Control> controls_;
        using Cells=QList<QPair<QRect,QPersistentModelIndex>>;
        std::function<Cells(QWidget*)> cells_;
        std::function<QVariantMap(QModelIndex)> roles_;
        std::function<QVariantMap()> appearance_;
        std::function<void(QModelIndex)> onPick_;
        int scope_=4;
        bool hadPick_=false;
        QPoint pickOffset_{-1,-1};
        struct Counter {
            qint64 calls_=0,totalNs_=0,maxNs_=0;
        };
        QMap<QString,Counter> counters_;
        QElapsedTimer elapsed_;
        bool measuring_=false;
        qint64 duration_=0;
        class Sample {
            GridAdapter* grid_;
            const char* key_;
            QElapsedTimer timer_;
        public:
            Sample(GridAdapter* Grid,const char* Key) : grid_(Grid && Grid->measuring_ ? Grid : nullptr),key_(Key)
            {
                if (grid_) timer_.start();
            }
            ~Sample()
            {
                if (!grid_) return;
                const auto Ns=timer_.nsecsElapsed();
                auto& C=grid_->counters_[QLatin1String(key_)];
                ++C.calls_; C.totalNs_+=Ns; C.maxNs_=qMax(C.maxNs_,Ns);
            }
        };
        void Measure(bool Enabled)
        {
            if (Enabled && !measuring_) {counters_.clear();elapsed_.start();}
            if (!Enabled && measuring_) duration_=elapsed_.elapsed();
            measuring_=Enabled;
        }
        QVariant Read(const QModelIndex& Index,int Role)
        {
            Sample Time(this,"model.data");
            return Index.data(Role);
        }
        bool MatchesRow(const QModelIndex& Index) const
        {
            return enabled_ && (!pickedOnly_ || scope_==1 || (picked_.isValid() && QModelIndex(picked_).siblingAtColumn(0)==Index.siblingAtColumn(0)))
                && (row_<0 || row_==Index.row());
        }
        template<class T>
        void State(T& State) const
        {
            for (const auto& Pair:{std::pair{"marked",&State.marked},std::pair{"focus",&State.cursor},
                std::pair{"hidden",&State.hidden},std::pair{"active",&State.active}}) {
                const int Mode=options_.value(Pair.first).toInt();
                if (Mode) *Pair.second=Mode==2;
            }
        }
        Qt::Alignment Align(Qt::Alignment Default) const
        {
            const int X=options_.value("alignment").toInt(),Y=options_.value("vertical").toInt();
            if (X) Default=(Default & ~Qt::AlignHorizontal_Mask) | (X==1?Qt::AlignLeft:X==2?Qt::AlignHCenter:Qt::AlignRight);
            if (Y) Default=(Default & ~Qt::AlignVertical_Mask) | (Y==1?Qt::AlignTop:Y==2?Qt::AlignVCenter:Qt::AlignBottom);
            return Default;
        }
        void Guides(QPainter* P,QRect Cell,QRect Text,QRect Icon,const QFont& Font,Qt::Alignment Alignment)
        {
            const QFontMetrics M(Font);
            const int Y=Alignment.testFlag(Qt::AlignTop)?Text.top():Alignment.testFlag(Qt::AlignBottom)?
                Text.bottom()+1-M.height():Text.top()+(Text.height()-M.height())/2;
            const int Baseline=Y+M.ascent();
            const auto Content=Icon.isValid()?Text.united(Icon):Text;
            if (scope_==6 && pickOffset_.x()>=0) {
                const auto Point=Cell.topLeft()+pickOffset_;
                last_["paintRegion"]=Icon.contains(Point)?"Icon":Text.contains(Point)?
                    (qAbs(Point.y()-Baseline)<=1?"Baseline":"Text"):Content.contains(Point)?"Content":"Cell";
                last_["offset"]=pickOffset_;
            }
            last_["baseline"]=Baseline;
            last_["contentRect"]=Content;
            last_["foreground"]=P->pen().color();
            last_["alignment"]=int(Alignment);
            P->save();P->setOpacity(1.0);P->setClipRect(Cell,Qt::IntersectClip);
            const auto Show=[&](const char* Key){return options_.value("showRects").toBool() || options_.value(Key).toBool();};
            auto Box=[&](const char* Key,QRect Rect,QColor Color){
                if (enabled_ && Show(Key) && Rect.isValid()) {P->setPen(Color);P->drawRect(Rect.adjusted(0,0,-1,-1));}
            };
            Box("showCell",Cell,QColor(48,139,255));
            Box("showContent",Content,QColor(177,97,247));
            Box("showText",Text,QColor(32,196,119));
            Box("showIconRect",Icon,QColor(255,151,36));
            if (enabled_ && Show("showBaseline")) {
                P->setPen(QColor(246,52,76));
                P->drawLine(Text.left(),Baseline,Text.right(),Baseline);
            }
            P->restore();
        }

        template<class T>
        void ViewControls(T* V)
        {
            if constexpr (requires { V->options().cellHeight(); }) {
                auto* O=&V->options();
                auto Add=[this,O](QString Key,QString Group,auto Get,auto Set,int Min,int Max,QStringList Items={}){
                    controls_[Key]={Group,[=]()->QVariant{
                        const auto Value=Get(O);
                        if constexpr (std::is_enum_v<std::decay_t<decltype(Value)>>) return int(Value);
                        else return Value;
                    },[=](QVariant Value){Set(O,static_cast<decltype(Get(O))>(Value.toInt()));},Min,Max,Items};
                };
                Add("autoHeight","행",[](auto* P){return P->rowAutoHeight();},[](auto* P,bool B){P->setRowAutoHeight(B);},0,1);
                Add("rowHeight","행",[](auto* P){return P->cellHeight();},[](auto* P,int N){P->setCellHeight(N);},12,240);
                Add("headerHeight","컬럼",[](auto* P){return P->columnHeight();},[](auto* P,int N){P->setColumnHeight(N);},12,160);
                Add("gridLines","그리기",[](auto* P){return P->gridLines();},[](auto* P,auto N){P->setGridLines(N);},0,6,
                    {"없음","가로·세로","가로·세로 2D","가로","가로 2D","세로","세로 2D"});
                Add("selectionMode","선택",[](auto* P){return P->selectionPolicy();},[](auto* P,auto N){P->setSelectionPolicy(N);},0,4,
                    {"기본 선택 무시","행","셀","다중 행","다중 셀"});
                Add("focusRect","선택",[](auto* P){return P->focusFrameEnabled();},[](auto* P,bool B){P->setFocusFrameEnabled(B);},0,1);
                Add("scrollMode","일반",[](auto* P){return P->scrollRowStyle();},[](auto* P,auto N){P->setScrollRowStyle(N);},0,1,{"항목","픽셀"});
                Add("scrollBars","일반",[](auto* P){return P->scrollBars();},[](auto* P,auto N){P->setScrollBars(N);},0,4,{"없음","양쪽","가로","세로","자동"});
                if constexpr (requires {V->bandedOptions().bandHeight();}) {
                    controls_["bandHeight"]={"컬럼",[V]{return V->bandedOptions().bandHeight();},
                        [V](QVariant N){V->bandedOptions().setBandHeight(N.toInt());},12,160};
                    controls_["bandsHeader"]={"컬럼",[V]{return V->bandedOptions().bandsHeader();},
                        [V](QVariant B){V->bandedOptions().setBandsHeader(B.toBool());},0,1};
                }
                if constexpr (requires {V->cardOptions().itemWidth();}) {
                    controls_["cardWidth"]={"카드",[V]{return V->cardOptions().itemWidth();},
                        [V](QVariant N){V->cardOptions().setItemWidth(N.toInt());},32,1024};
                    controls_["cardMargin"]={"카드",[V]{return V->cardOptions().itemMargin();},
                        [V](QVariant N){V->cardOptions().setItemMargin(N.toInt());},0,96};
                    controls_["cardPadding"]={"카드",[V]{return V->cardOptions().itemPadding();},
                        [V](QVariant N){V->cardOptions().setItemPadding(N.toInt());},0,96};
                    controls_["captionHeight"]={"카드",[V]{return V->cardOptions().itemTitleHeight();},
                        [V](QVariant N){V->cardOptions().setItemTitleHeight(N.toInt());},0,128};
                }
                if constexpr (requires {V->treeOptions().indentation();}) {
                    controls_["treeIndent"]={"행",[V]{return V->treeOptions().indentation();},{},0,0};
                }
            }
        }
        template<class G>
        void Surface(G* Grid)
        {
            cells_=[Grid](QWidget* Top){
                Cells Out;
                if (Grid->window()!=Top->window()) return Out;
                const auto Origin=Top->mapFromGlobal(Grid->viewport()->mapToGlobal(QPoint()));
                for (const auto& H:Grid->hitInfoAll())
                    if (H.info()==decltype(H.info())::Cell && H.modelIndex().isValid() && H.rect().intersects(Grid->viewport()->rect()))
                        Out.append({H.rect().translated(Origin),QPersistentModelIndex(H.modelIndex())});
                return Out;
            };
            hit_=[Grid](QPoint Global){
                const auto H=Grid->hitInfo(Grid->viewport()->mapFromGlobal(Global));
                return H.info()==decltype(H.info())::Cell?H.modelIndex():QModelIndex();
            };
        }
        template<class T,class G>
        static GridAdapter* Bind(G* Owner, T* View, QString Name, bool FileList=false)
        {
            auto* Adapter=new GridAdapter(Owner);
            Adapter->ViewControls(View);
            if constexpr (requires {Owner->hitInfoAll();}) Adapter->Surface(Owner);
            if constexpr (std::is_base_of_v<QObject,T>)
                QObject::connect(View,&QObject::destroyed,Adapter,[Adapter]{delete Adapter;});
            if constexpr (requires {View->selection()->selectedRowIndexes();})
                Adapter->controls_["selectedRows"]={"선택",[View]{return View->selection()?int(View->selection()->selectedRowIndexes().size()):0;},{},0,0};
            Adapter->snapshot_=[View,Name] {
                return QVariantMap{{"view",Name},{"rows",View->getRowCount()},{"columns",View->getColumnCount()},
                    {"focusedRow",View->focusedRowIndex()},{"rowAutoHeight",View->options().rowAutoHeight()},
                    {"gridLines",int(View->options().gridLines())}};
            };
            Adapter->alternating_=[View]{return View->options().alternatingRowColors();};
            Adapter->setAlternating_=[View](bool Value){View->options().setAlternatingRowColors(Value);};
            if (FileList) {
                Adapter->options_={{"enabled",false},{"pickedOnly",true},{"row",-1},{"column",-1},{"margin",0},{"iconGap",0},
                    {"iconSize",0},{"showIcon",true},{"dim",false},{"bold",false},{"foreground",QColor()},
                    {"display",QString()},{"showRects",false},{"showCell",false},{"showIconRect",false},
                    {"showContent",false},{"showText",false},{"showBaseline",false},{"alignment",0},{"vertical",0},
                    {"applyFontRole",true},{"applyColorRole",true},{"drawTreeLines",true},{"drawEffects",true},
                    {"drawFocus",true},{"cut",0},{"playing",0},{"hidden",0},{"marked",0},{"focus",0},
                    {"active",0},{"readOnly",0},{"hover",false},{"depth",-1},{"font",Owner->font()},{"overrideFont",false},
                    {"background",QColor()},{"elide",0}};
            }
            return Adapter;
        }
        bool Matches(const QModelIndex& Index) const
        {
            if (!enabled_) return false;
            if (pickedOnly_ && scope_!=1) {
                if (!picked_.isValid() || picked_.model()!=Index.model()) return false;
                if (scope_==2 && !MatchesRow(Index)) return false;
                if (scope_==3 && picked_.column()!=Index.column()) return false;
                if (scope_>=4 && picked_!=Index) return false;
            }
            const int Row=Index.row(),Column=Index.column();
            return (row_<0 || row_==Row) && (column_<0 || column_==Column);
        }
        void Pick(QPoint Global,int Scope=4)
        {
            if (!hit_) return;
            scope_=Scope;
            picked_=hit_(Global);
            hadPick_=picked_.isValid();
            pickOffset_=QPoint(-1,-1);
            if (Scope==6 && hadPick_ && cells_) {
                auto* Top=static_cast<QWidget*>(parent())->window();
                const auto Local=Top->mapFromGlobal(Global);
                for (const auto& Cell:cells_(Top))
                    if (Cell.second==picked_ && Cell.first.contains(Local)) {pickOffset_=Local-Cell.first.topLeft();break;}
            }
            if (onPick_) onPick_(picked_);
            last_.clear();
            paints_=0;
            static_cast<QWidget*>(parent())->update();
            for(auto* Child:parent()->findChildren<QWidget*>()) Child->update();
        }
        void Set(const QString& Key,const QVariant& Value)
        {
            options_[Key]=Value;
            enabled_=options_.value("enabled").toBool();
            pickedOnly_=options_.value("pickedOnly").toBool();
            row_=options_.value("row").toInt();
            column_=options_.value("column").toInt();
            last_.clear();
            paints_=0;
        }
        void Painted(QString Delegate,int Row,int Column,QRect Cell,QRect Text,QRect Icon,QFont Font)
        {
            last_={{"delegate",Delegate},{"modelRow",Row},{"modelColumn",Column},
                {"cellRect",Cell},{"textRect",Text},{"iconRect",Icon},{"paintFont",Font},{"paints",++paints_}};
        }
        QPersistentModelIndex picked_;
        std::function<QModelIndex(QPoint)> hit_;
        std::function<QVariantMap()> snapshot_;
        std::function<bool()> alternating_;
        std::function<void(bool)> setAlternating_;
        QVariantMap options_,last_;
    private:
        bool enabled_=false,pickedOnly_=true;
        int row_=-1,column_=-1;
        qint64 paints_=0;
    };
}
