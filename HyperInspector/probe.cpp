#include "stdafx.h"
#include "probe.hpp"

/// 모듈
#include "channel.hpp"
#include "properties.hpp"
#include "gridAdapter.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"

namespace hc::inspector
{
    struct SignalAccess : QObject {
        static int Count(QObject* Object,const QByteArray& Signature)
        {
            auto Method=&SignalAccess::receivers;
            return (Object->*Method)(("2"+Signature).constData());
        }
    };
    QJsonArray Methods(QObject* Object)
    {
        QJsonArray Rows;
        QPointer<QObject> Target=Object;
        if (!Target || Sensitive(qobject_cast<QWidget*>(Target.data()))) return {};
        const auto* Meta=Target->metaObject();
        for (int I=0;Target && I<Meta->methodCount() && Rows.size()<1024;++I) {
            const auto M=Meta->method(I);
            const bool Signal=M.methodType()==QMetaMethod::Signal;
            if (!Signal && M.methodType()!=QMetaMethod::Slot) continue;
            const auto Sig=M.methodSignature();
            Rows.append(QJsonArray{Signal?"Signal":"Slot",QString::fromLatin1(Sig).left(256),
                Signal?QString::number(SignalAccess::Count(Target,Sig)):QStringLiteral("—"),M.enclosingMetaObject()->className()});
        }
        return Rows;
    }
    QJsonObject ResourcePage(const QJsonObject& Request)
    {
        const auto Path=Request["path"].toString();
        if (!Path.startsWith(":/") || Path.size()>1024 || Path.contains("..") || Path.contains('\\') || Path.mid(1).contains(':')) return {};
        const QFileInfo File(Path);
        if (File.isDir()) {
            QJsonArray Result;
            const auto Children=QDir(Path).entryInfoList(QDir::Dirs|QDir::Files|QDir::NoDotAndDotDot,QDir::DirsFirst|QDir::Name);
            const auto Offset=qBound(0,Request["offset"].toInt(),int(Children.size()));
            for (int I=Offset;I<Children.size() && I<Offset+256;++I) {
                const auto& F=Children[I];
                Result.append(QJsonArray{F.filePath(),F.isDir(),F.size()});
            }
            return {{"resources",Result},{"path",Path},{"offset",Offset},{"total",int(Children.size())}};
        }
        QByteArray Data;
        if (File.size()<=2097152 && QStringList{"png","ico","jpg","jpeg","bmp","webp","svg"}.contains(File.suffix().toLower())) {
            QImageReader Reader(Path);
            const auto Size=Reader.size();
            if (Size.isValid() && Size.width()<=4096 && Size.height()<=4096) {
                Reader.setScaledSize(Size.scaled(192,192,Qt::KeepAspectRatio));
                QBuffer Buffer(&Data);Buffer.open(QIODevice::WriteOnly);
                Reader.read().save(&Buffer,"PNG");
            }
        }
        return {{"resourceImage",QString::fromLatin1(Data.toBase64())},{"path",Path}};
    }

    class Overlay final : public QWidget
    {
    public:
        bool capturing_=false;
        explicit Overlay(QWidget* Parent) : QWidget(Parent)
        {
            setObjectName("hc.inspector.overlay");
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_NoSystemBackground);
            setFocusPolicy(Qt::NoFocus);
        }
    protected:
        void paintEvent(QPaintEvent*) override
        {
            if (capturing_) return;
            QPainter P(this);
            P.setPen(QPen(palette().highlight().color(),2));
            auto Color=palette().highlight().color(); Color.setAlpha(30);
            P.setBrush(Color);
            P.drawRect(rect().adjusted(1,1,-1,-1));
        }
    };

    class Probe final : public QObject
    {
    public:
        Probe(QObject* Owner, QWidget* Root) : QObject(Owner), root_(Root), viewer_(Root!=nullptr)
        {
            qApp->installEventFilter(this);
            connect(qApp,&QCoreApplication::aboutToQuit,this,[this]{ stop(); });
            connect(&timer_, &QTimer::timeout,this,[this]{ tick(); });
        }
        ~Probe() override
        {
            if (qApp) qApp->removeEventFilter(this);
            stop();
        }

    private:
        QPointer<QWidget> root_;
        bool viewer_=false;
        QPointer<Overlay> overlay_;
        QPointer<QLocalSocket> socket_;
        QPointer<Channel> channel_;
        QPointer<QObject> selected_;
        QHash<qint64,QPointer<QObject>> nodes_;
        QHash<QObject*,qint64> ids_;
        qint64 serial_=0, current_=0;
        QPointer<GridAdapter> measured_;
        QList<QPointer<GridAdapter>> touched_;
        qint64 rateMs_=0;
        Changes changes_;
        QTimer timer_;
        QElapsedTimer elapsed_;
        bool attached_=false, content_=false, capture_=false, picking_=false, consume_=false;
        bool profiling_=false, busy_=false, selectedOnly_=true;
        QHash<int,int> counts_;
        QJsonArray events_;
        qint64 ticks_=0;
        int attempts_=0;
        QString session_;
        struct Frame {
            qint64 serial_=0;
            QPointer<QWidget> top_;
            QSize size_;
            QHash<GridAdapter*,QList<QPair<QRect,QPersistentModelIndex>>> cells_;
        };
        Frame frame_,previous_;
        bool crop_=false,pinPopup_=false,watchPopup_=false,frozen_=false;
        QPointer<QWidget> popup_;
        struct DialogEntry {
            QPointer<QWidget> window_;
            QPointer<QObject> previous_;
        };
        QList<DialogEntry> dialogs_;
        QPointer<QWidget> lastShown_;
        bool windowsChanged_=false;
        int mode_=4;
        bool selectAt(const QJsonObject& Request)
        {
            const auto Serial=Request["frame"].toInteger();
            const auto& F=frame_.serial_==Serial?frame_:previous_;
            auto* W=qobject_cast<QWidget*>(nodes_.value(Request["id"].toInteger()).data());
            const QPoint Point(Request["x"].toInt(-1),Request["y"].toInt(-1));
            if (!Serial || F.serial_!=Serial || !F.top_ || !owns(W) || !content_ || !capture_ ||
                Sensitive(W) || !W->isVisible() || F.top_->size()!=F.size_ || !F.top_->rect().contains(Point)) return false;
            const auto Global=F.top_->mapToGlobal(Point);
            auto* Under=F.top_->childAt(Point);
            if ((Under?Under:F.top_.data())!=W) return false;
            const int Mode=qBound(0,Request["mode"].toInt(4),6);
            if (auto* Grid=GridAdapter::Find(W); Grid && Mode) {
                if (Grid->hit_ && Mode>=2) {
                    const auto Now=Grid->hit_(Global);
                    if (Grid->cells_) {
                        const auto Cells=F.cells_.value(Grid);
                        const auto At=std::find_if(Cells.cbegin(),Cells.cend(),[Point](const auto& C){return C.first.contains(Point);});
                        if (At!=Cells.cend() && (!At->second.isValid() || At->second!=Now)) return false;
                        if (At==Cells.cend() && Now.isValid()) return false;
                    }
                }
                Grid->Pick(Global,Mode);
            }
            selected_=Inspectable(W);
            current_=identify(selected_);
            showOutline(qobject_cast<QWidget*>(selected_.data()));
            send({{"picked",current_},{"tree",tree()},{"mode",GridAdapter::Find(W)?Mode:0}});
            return true;
        }

        bool owns(QWidget* W) const
        {
            if (!viewer_) return W!=nullptr;
            for (;W;W=W->parentWidget()) if (W==root_) return true;
            return false;
        }
        void stop()
        {
            attached_=false; picking_=false; profiling_=false; consume_=false;
            content_=false; capture_=false;
            crop_=pinPopup_=watchPopup_=frozen_=false; popup_.clear();
            dialogs_.clear();lastShown_.clear();windowsChanged_=false;
            frame_={};previous_={};
            timer_.stop();
            auto* Old=socket_.data();
            socket_.clear(); channel_.clear();
            if (Old) {
                Old->disconnect(this);
                Old->abort(); Old->deleteLater();
            }
            delete overlay_.data();
            if (measured_) measured_->Measure(false);
            measured_.clear();
            if (changes_.Restore()) qWarning("HyperInspector: external changes preserved");
            for (auto Grid:touched_) if (Grid) {
                Grid->Measure(false);
                Grid->picked_=QModelIndex();
                Grid->hadPick_=false;
                Grid->last_.clear();Grid->counters_.clear();
            }
            touched_.clear();
            nodes_.clear(); ids_.clear(); current_=0;selected_.clear();
            events_=QJsonArray(); counts_.clear(); session_.clear();
        }
        void start()
        {
            if (!AllowedProcess() || !session_.isEmpty() || busy_) return;
            QScopedValueRollback Guard(busy_,true);
            if (!viewer_) {
                const auto Program=QDir(QCoreApplication::applicationDirPath()).filePath("HyperInspector.exe");
                if (!QFileInfo::exists(Program)) return;
                const auto Confirm=hc::ui::MessageDialog::question(QApplication::activeWindow(),tr("HyperInspector"),
                    tr("이 앱의 화면과 속성을 로컬 HyperInspector에 공개하고 임시 편집을 허용할까요?\n연결하면 문구와 화면을 표시합니다. 검사기에서 각각 끌 수 있습니다."),
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::Yes);
                if (Confirm!=QMessageBox::Yes) return;
            }
            attempts_=0;
            session_=QUuid::createUuid().toString(QUuid::WithoutBraces);
            tryConnect();
        }
        void tryConnect()
        {
            if (session_.isEmpty() || socket_) return;
            auto* S=new QLocalSocket(this);
            socket_=S;
            connect(S,&QLocalSocket::connected,this,[this,S]{
                quint32 Pid=0;
                if (Peer(S,true,Pid).compare("HyperInspector.exe",Qt::CaseInsensitive)!=0) { stop();return; }
                channel_=new Channel(S);
                channel_->receive_=[this](const QJsonObject& Request) { handle(Request); };
                QJsonObject Hello{{"version",1},{"product",viewer_?"HyperViewer":QCoreApplication::applicationName()}};
                if (viewer_) Hello["parent"]=QCoreApplication::arguments().value(2).toInt();
                send(Hello);
                QTimer::singleShot(30000,S,[this,S]{ if (socket_==S && !attached_) stop(); });
            });
            connect(S,&QLocalSocket::disconnected,this,[this,S]{ if (socket_==S) stop(); });
            connect(S,&QLocalSocket::errorOccurred,this,[this,S](QLocalSocket::LocalSocketError){
                if (socket_!=S) return;
                if (channel_ || ++attempts_>24 || viewer_) { stop();return; }
                socket_.clear(); S->deleteLater();
                if (attempts_==1)
                    QProcess::startDetached(QDir(QCoreApplication::applicationDirPath()).filePath("HyperInspector.exe"),QStringList());
                QTimer::singleShot(180,this,[this]{tryConnect();});
            });
            S->connectToServer(Endpoint());
        }
        void send(QJsonObject Message)
        {
            Message["session"]=session_;
            if(channel_) channel_->Send(Message);
        }
        qint64 identify(QObject* Object)
        {
            if (ids_.contains(Object) && nodes_.value(ids_.value(Object))==Object) return ids_.value(Object);
            const auto Id=++serial_;
            nodes_.insert(Id,Object);ids_.insert(Object,Id);
            return Id;
        }
        bool dialog(QWidget* W) const
        {
            if (!W || !W->isWindow() || W==root_ || !owns(W) || Sensitive(W)) return false;
            const auto Type=W->windowType();
            if (Type==Qt::Popup || Type==Qt::ToolTip) return false;
            return qobject_cast<QDialog*>(W) || Type==Qt::Dialog || Type==Qt::Sheet ||
                ((Type==Qt::Window || Type==Qt::Tool) && W->parentWidget());
        }
        QWidget* primaryWindow() const
        {
            if (viewer_) return root_;
            QWidget* Best=nullptr;
            for (auto* W:QApplication::topLevelWidgets()) {
                if (!W->isVisible() || Sensitive(W) || dialog(W) || W->windowType()!=Qt::Window) continue;
                if (!Best || W->width()*W->height()>Best->width()*Best->height()) Best=W;
            }
            return Best;
        }
        // Show and Hide may run inside a modal event loop or during destruction.
        // Reconcile on the GUI timer once layouts and visibility have settled.
        void syncWindows()
        {
            windowsChanged_=false;
            auto* Modal=QApplication::activeModalWidget();
            auto* Foreground=dialog(Modal)?Modal:lastShown_.data();
            if (!Foreground) Foreground=QApplication::activeWindow();
            lastShown_.clear();
            QList<QWidget*> Visible;
            for (auto* W:QApplication::topLevelWidgets()) {
                if (W->isVisible() && dialog(W)) Visible.append(W);
            }
            if (Visible.removeOne(Foreground)) Visible.append(Foreground);
            auto Next=selected_;
            for (int I=int(dialogs_.size())-1;I>=0;--I) {
                const auto Entry=dialogs_.at(I);
                if (Entry.window_ && Visible.removeOne(Entry.window_)) continue;
                if (I+1<dialogs_.size()) dialogs_[I+1].previous_=Entry.previous_;
                else Next=Entry.previous_;
                dialogs_.removeAt(I);
            }
            if (!Next) Next=primaryWindow();
            for (auto* W:Visible) {
                dialogs_.append({W,Next});
                Next=W;
            }
            if (auto* W=qobject_cast<QWidget*>(Next.data()); W && !W->isVisible())
                Next=dialogs_.isEmpty()?primaryWindow():dialogs_.last().window_.data();
            if (watchPopup_ && !Visible.isEmpty()) {
                watchPopup_=frozen_=false;
                popup_.clear();
            }
            if (!watchPopup_ && (Next!=selected_ || !current_ || !selected_)) {
                delete overlay_.data();
                selected_=Next;
                current_=Next?identify(Next):0;
                send({{"tree",tree()},{"picked",current_},{"windowChanged",true}});
            } else send({{"tree",tree()}});
        }
        void enumerate(QObject* O, qint64 Parent, QJsonArray& Out, int Depth=0)
        {
            if (!O || O==this || O==overlay_ || Out.size()>=1500 || Depth>48) return;
            auto* W=qobject_cast<QWidget*>(O);
            if (Sensitive(W)) return;
            if (Depth && W && std::any_of(dialogs_.cbegin(),dialogs_.cend(),
                [W](const auto& Entry){return Entry.window_==W;})) return;
            const auto Id=identify(O);
            Out.append(QJsonObject{{"id",Id},{"parent",Parent},{"name",O->objectName().left(100)},
                {"class",O->metaObject()->className()},{"visible",W && W->isVisible()},{"widget",bool(W)}});
            for (auto* Child : O->children()) {
                if (Out.size()>=1500) break;
                if (Child->isWidgetType() || qobject_cast<QAction*>(Child) || qobject_cast<QLayout*>(Child) ||
                    qobject_cast<QAbstractItemModel*>(Child) || qobject_cast<QAbstractItemDelegate*>(Child))
                    enumerate(Child,Id,Out,Depth+1);
            }
        }
        QJsonArray tree()
        {
            QJsonArray Out;
            // Give visible dialogs priority over the main window's 1,500-node budget.
            for (auto I=dialogs_.crbegin();I!=dialogs_.crend();++I) enumerate(I->window_,0,Out);
            if (viewer_) enumerate(root_,0,Out);
            else {
                auto Windows=QApplication::topLevelWidgets();
                std::stable_sort(Windows.begin(),Windows.end(),[](auto* A,auto* B){return A->isVisible()>B->isVisible();});
                for (auto* W : Windows)
                    if (!W->parentWidget() && !(W->isVisible() && dialog(W))) enumerate(W,0,Out);
            }
            if (nodes_.size()>3000) {
                for(auto It=nodes_.begin();It!=nodes_.end();) {
                    if (!It.value()) It=nodes_.erase(It);
                    else ++It;
                }
                ids_.clear();
                for(auto It=nodes_.begin();It!=nodes_.end();++It) ids_.insert(It.value(),It.key());
            }
            return Out;
        }
        void showOutline(QWidget* W)
        {
            delete overlay_.data();
            if (!owns(W) || !W->isVisible() || Sensitive(W)) return;
            overlay_=new Overlay(W);
            overlay_->setGeometry(W->rect());overlay_->show();overlay_->raise();
        }
        void regions(QWidget* W,QPoint Origin,QRect Clip,QJsonArray& Out,int Depth=0)
        {
            if (Out.size()>=1500 || Depth>48 || W==overlay_ || !W->isVisible() || Sensitive(W)) return;
            Clip=Clip.intersected(QRect(Origin,W->size()));
            if (Clip.isEmpty()) return;
            Out.append(QJsonArray{identify(W),Clip.x(),Clip.y(),Clip.width(),Clip.height()});
            for (auto* Object:W->children()) {
                auto* Child=qobject_cast<QWidget*>(Object);
                if (Child && !Child->isWindow() && !Child->testAttribute(Qt::WA_TransparentForMouseEvents))
                    regions(Child,Origin+Child->pos(),Clip,Out,Depth+1);
            }
        }

        QByteArray capture(QWidget* W,QJsonObject& Msg)
        {
            if (!capture_ || !content_ || !owns(W) || !W->isVisible() || Sensitive(W)) return {};
            QWidget* Top=crop_ ? W : W->window();
            if (!crop_ && viewer_ && Top==root_->window()) Top=root_;
            if (!Top || Top->width()>8192 || Top->height()>8192) return {};
            for (auto* Child : Top->findChildren<QWidget*>()) {
                if (Child->window()==Top->window() && Child->isVisible() && (Sensitive(Child) || Child->inherits("QWindowContainer") ||
                    Child->inherits("QWebEngineView") || Child->inherits("QAxWidget"))) return {};
            }
            const QSize Size=Top->size().boundedTo(QSize(1400,900));
            QImage Image(Top->size().scaled(Size,Qt::KeepAspectRatio),QImage::Format_RGB32);
            if (Image.isNull()) return {};
            Image.fill(Qt::white);
            QPainter P(&Image);
            P.scale(double(Image.width())/Top->width(),double(Image.height())/Top->height());
            if (overlay_) overlay_->capturing_=true;
            Top->render(&P);
            if (overlay_) overlay_->capturing_=false;
            P.end();
            QByteArray Data;
            QBuffer Buffer(&Data);Buffer.open(QIODevice::WriteOnly);
            if (!Image.save(&Buffer,"PNG")) return {};
            // Preserve logical coordinates even for detailed, high-entropy windows.
            if (Data.size()>480000) {
                Buffer.close();
                Data.clear();
                Buffer.open(QIODevice::WriteOnly);
                if (!Image.scaled(QSize(400,300),Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&Buffer,"PNG") || Data.size()>480000) return {};
            }
            QJsonArray Areas;
            regions(Top,{},Top->rect(),Areas);
            previous_=std::move(frame_);
            frame_={previous_.serial_+1,Top,Top->size()};
            if (auto* Grid=GridAdapter::Find(Top); Grid && Grid->cells_)
                frame_.cells_.insert(Grid,Grid->cells_(Top));
            for(auto* O:Top->findChildren<QObject*>()) {
                auto* Grid=dynamic_cast<GridAdapter*>(O);
                if (Grid && !frame_.cells_.contains(Grid) && Grid->cells_ && static_cast<QWidget*>(Grid->parent())->isVisible())
                    frame_.cells_.insert(Grid,Grid->cells_(Top));
            }
            Msg["frame"]=frame_.serial_;
            Msg["regions"]=Areas;
            Msg["width"]=Top->width();
            Msg["height"]=Top->height();
            return Data.toBase64();
        }
        void snapshot(bool Image)
        {
            if (!attached_ || frozen_) return;
            auto* Grid=GridAdapter::Find(qobject_cast<QWidget*>(selected_.data()));
            if (measured_ && measured_!=Grid) measured_->Measure(false);
            measured_=Grid;
            if (Grid) {
                if (!touched_.contains(Grid)) touched_.append(Grid);
                Grid->Measure(profiling_);
            }
            QJsonArray Values;
            qsizetype Bytes=0;
            for (const auto& F : Describe(selected_,content_)) {
                const auto Field=F.Describe();
                Bytes+=QJsonDocument(Field).toJson(QJsonDocument::Compact).size();
                if (Bytes>180000) break;
                Values.append(Field);
            }
            if (content_ && pinPopup_ && popup_) {
                for (auto* Action:popup_->actions().mid(0,80)) {
                    const auto Name=Action->objectName().isEmpty()?QString::number(Values.size()):Action->objectName();
                    Values.append(Field{"Popup",Name,Action->shortcut().toString(),Action->text().left(120)}.Describe());
                }
            }
            QJsonObject Msg{{"id",current_},{"values",Values},{"alive",bool(selected_)}};
            Msg["content"]=content_;
            Msg["capture"]=capture_;
            if (Image) Msg["png"]=QString::fromLatin1(capture(qobject_cast<QWidget*>(selected_.data()),Msg));
            send(Msg);
        }
        void handle(const QJsonObject& Request)
        {
            if (Request.value("session").toString()!=session_ || busy_) return;
            QScopedValueRollback Guard(busy_,true);
            const auto Op=Request["op"].toString();
            if (Op=="detach") {stop();return;}
            if (Op=="attach" && !attached_) {
                attached_=true;
                elapsed_.start(); timer_.start(250);
                content_=Request["content"].toBool();
                capture_=content_ && Request["capture"].toBool();
                syncWindows();
                snapshot(true);
                return;
            }
            if (!attached_) return;
            if (Op=="tree") {syncWindows();snapshot(true);return;}
            if (Op=="select" || Op=="pick") {watchPopup_=frozen_=false;popup_.clear();}
            if (frozen_ && Op!="options" && Op!="tree" && Op!="restore") return;
            if (Op=="methods") {send({{"methods",Methods(selected_)}});return;}
            if (Op=="resources") {send(ResourcePage(Request));return;}
            if (Op=="clearRates") {
                counts_.clear(); rateMs_=0;
                if (measured_) {measured_->counters_.clear();measured_->elapsed_.start();}
                snapshot(false);return;
            }
            if (Op=="options") {
                content_=Request["content"].toBool(); capture_=Request["capture"].toBool() && content_;
                crop_=Request["crop"].toBool();
                pinPopup_=capture_ && Request["popup"].toBool();
                if (!pinPopup_) {watchPopup_=frozen_=false;popup_.clear();}
                profiling_=Request["profile"].toBool(); selectedOnly_=Request["only"].toBool(true);
                if (capture_ && !selected_) syncWindows();
                if(!profiling_) counts_.clear();
                send({{"changes",changes_.List(content_)},{"ok",true},{"content",content_}});
            } else if (Op=="pick") {
                mode_=qBound(0,Request["mode"].toInt(4),6);
                picking_=true;
                return;
            } else if (Op=="point") {
                if (!selectAt(Request)) send({{"notice","화면 또는 셀이 바뀌었습니다. 다시 선택하세요."}});
            } else if (Op=="select") {
                current_=Request["id"].toInteger();
                selected_=nodes_.value(current_);
                if (auto* W=qobject_cast<QWidget*>(selected_.data())) selected_=Inspectable(W);
                showOutline(qobject_cast<QWidget*>(selected_.data()));
            } else {
                bool Ok=false;
                if (Op=="set" && selected_ && current_==Request["id"].toInteger())
                    Ok=changes_.Set(selected_,Request["key"].toString(),Request["expected"].toString(),Request["value"].toString(),content_);
                else if (Op=="dynamic" && content_ && selected_ && current_==Request["id"].toInteger()) {
                    const auto Convert=[](QJsonValue V)->QVariant{
                        if (V.isDouble()) return V.toInt();
                        if (V.isBool() || V.isString()) return V.toVariant();
                        return {};
                    };
                    Ok=changes_.Dynamic(selected_,Request["name"].toString(),Convert(Request["value"]),Convert(Request["before"]));
                } else if (Op=="replay" && content_) {
                    const auto All=tree();
                    QList<QPointer<QObject>> Candidates;
                    for (auto V:All) Candidates.append(nodes_.value(V.toObject()["id"].toInteger()));
                    if (All.size()<1500) Ok=changes_.Replay(Request["rows"].toArray(),Candidates);
                }
                else if (Op=="reset" && selected_ && current_==Request["id"].toInteger())
                    Ok=changes_.Reset(selected_,Request["key"].toString());
                else if (Op=="undo") Ok=changes_.Undo();
                else if (Op=="redo") Ok=changes_.Redo();
                else if (Op=="restore") Ok=changes_.Restore()==0;
                send({{"ok",Ok},{"changes",changes_.List(content_)},{"content",content_}});
            }
            snapshot(true);
        }
        void tick()
        {
            if (!attached_ || busy_) return;
            QScopedValueRollback Guard(busy_,true);
            const auto Delay=elapsed_.restart();
            if (profiling_) rateMs_+=Delay;
            if (++ticks_%4==0 && profiling_) {
                QJsonObject Rates;
                for(auto It=counts_.begin();It!=counts_.end();++It)
                    Rates[QString::number(It.key())]=qRound(It.value()*1000./qMax<qint64>(1,rateMs_));
                rateMs_=0;
                counts_.clear();send({{"rates",Rates}});
            }
            if (Delay>300 || !events_.isEmpty()) {
                send({{"events",events_},{"late",std::max<qint64>(0,Delay-250)}});
                events_=QJsonArray();
            }
            if (windowsChanged_ || (!dialogs_.isEmpty() && !dialogs_.last().window_)) {
                syncWindows();
                snapshot(true);
                return;
            }
            if (watchPopup_ && (!popup_ || !popup_->isVisible())) {
                if (!frozen_) send({{"frozen",true}});
                frozen_=true;
                return;
            }
            if (selected_) snapshot(capture_ && ticks_%2==0);
            else if(current_) {current_=0;snapshot(true);}
        }
        bool eventFilter(QObject* Object,QEvent* Event) override
        {
            if (!attached_ && Event->type()!=QEvent::KeyPress) return false;
            auto* W=qobject_cast<QWidget*>(Object);
            if (!owns(W) || W==overlay_) return false;
            if (attached_ && (Event->type()==QEvent::Show || Event->type()==QEvent::Hide) && dialog(W)) {
                windowsChanged_=true;
                if (Event->type()==QEvent::Show) lastShown_=W;
            }
            if (busy_) return false;
            if (Event->type()==QEvent::Resize && W==selected_ && overlay_) overlay_->setGeometry(W->rect());
            if (Event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key()==Qt::Key_Escape && overlay_ && !picking_) {
                overlay_->hide();
                return false;
            }
            if (Event->type()==QEvent::KeyPress) {
                const auto* Key=static_cast<QKeyEvent*>(Event);
                if (Key->key()==Qt::Key_I && Key->modifiers()==(Qt::ControlModifier|Qt::AltModifier|Qt::ShiftModifier)) {
                    if (!Key->isAutoRepeat()) QTimer::singleShot(0,this,[this]{if (attached_) picking_=true;else start();});
                    return true;
                }
                if (picking_ && Key->key()==Qt::Key_Escape) { picking_=false;return true; }
            }
            if (!attached_) return false;
            if (pinPopup_ && Event->type()==QEvent::Show && W->windowType()==Qt::Popup && W->isWindow() && !Sensitive(W)) {
                QTimer::singleShot(0,this,[this,Top=QPointer<QWidget>(W)]{
                    if (!attached_ || busy_ || !pinPopup_ || !Top || !Top->isVisible()) return;
                    QScopedValueRollback Guard(busy_,true);
                    popup_=Top; watchPopup_=true;frozen_=false;
                    selected_=Top;current_=identify(Top);
                    send({{"picked",current_},{"tree",tree()}});
                    snapshot(true);
                });
            }
            if (picking_ && Event->type()==QEvent::WindowDeactivate) picking_=false;
            if (consume_ && Event->type()==QEvent::MouseButtonRelease) { consume_=false;return true; }
            if (picking_ && Event->type()==QEvent::MouseButtonPress) {
                picking_=false;consume_=true;
                if (!Sensitive(W)) {
                    if (auto* Grid=GridAdapter::Find(W); Grid && mode_)
                        Grid->Pick(static_cast<QMouseEvent*>(Event)->globalPosition().toPoint(),mode_);
                    W=Inspectable(W);current_=identify(W); selected_=W;
                    QTimer::singleShot(0,this,[this] {
                        if (!attached_) return;
                        showOutline(qobject_cast<QWidget*>(selected_.data()));
                        send({{"tree",tree()},{"picked",current_},{"mode",GridAdapter::Find(qobject_cast<QWidget*>(selected_.data()))?mode_:0}});snapshot(true);
                    });
                }
                return true;
            }
            if (profiling_ && (!selectedOnly_ || W==selected_)) ++counts_[int(Event->type())];
            if (events_.size()<64 && (Event->type()==QEvent::FocusIn || Event->type()==QEvent::FocusOut ||
                Event->type()==QEvent::MouseButtonPress) && !Sensitive(W)) {
                events_.append(QJsonObject{{"type",int(Event->type())},{"object",W->metaObject()->className()},
                    {"time",QTime::currentTime().toString("HH:mm:ss.zzz")}});
            }
            return false;
        }
    };

    QObject* Install(QObject* Owner,QWidget* ViewerRoot)
    {
        return new Probe(Owner,ViewerRoot);
    }
}
