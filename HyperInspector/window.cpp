#include "stdafx.h"
#include "window.hpp"

/// 모듈
#include "channel.hpp"
#include "inspectorTable.hpp"
#include "preview.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/SegmentedControl.h>

namespace hc::inspector
{
    namespace
    {
        InspectorTable* table(const QStringList& Headers)
        {
            return new InspectorTable(Headers);
        }
        QString eventName(int Type)
        {
            const auto Meta=QMetaEnum::fromType<QEvent::Type>();
            const auto* Name=Meta.valueToKey(Type);
            return Name ? QString::fromLatin1(Name) : QString::number(Type);
        }
        struct Session {
            QPointer<Channel> channel_;
            QPointer<QLocalSocket> socket_;
            QString id_,name_,file_;
            quint32 pid_=0,parent_=0;
            qint64 selected_=0;
            int pendingMode_=-1;
            QJsonArray tree_,values_,changes_,events_;
            QJsonObject rates_;
            QJsonArray regions_;
            qint64 frame_=0;
            QSize source_;
            QPixmap image_,reference_;
            QImage pixels_;
            bool popup_=false,crop_=false,frozen_=false;
            bool content_=true,capture_=true,profile_=false,only_=true;
        };
    }

    class Window::Impl final : public QObject
    {
    public:
        explicit Impl(Window* Window) : owner_(Window)
        {
            Window->setWindowTitle("HyperInspector");
            Window->resize(1370,860);
            auto* Toolbar=Window->addToolBar(tr("검사"));
            Toolbar->setMovable(false);
            targets_->setMinimumWidth(240);
            targets_->setPlaceholderText(tr("연결 대기"));
            content_->setToolTip(tr("버튼이나 라벨의 text 속성을 확인하고 임시 편집합니다."));
            capture_->setToolTip(tr("문구 공개 후 대상 창을 캡처합니다. 민감한 입력란이 보이면 중지합니다."));
            sections_->setToolTip(tr("Grid의 enabled를 켜면 선택한 패널의 Delegate 미리보기가 적용됩니다."));
            Toolbar->addWidget(targets_);
            mode_->addItems({"Widget","View","Row","Column","Cell","Delegate","Paint Region"});
            mode_->setCurrentIndex(4);
            Toolbar->addWidget(mode_);
            Toolbar->addAction(tr("요소 선택"),QKeySequence("Ctrl+Shift+C"),this,[this]{send("pick",{{"mode",mode_->currentIndex()}});status(tr("대상 창에서 클릭하세요. Esc로 취소합니다."));});
            Toolbar->addAction(tr("새로 고침"),QKeySequence::Refresh,this,[this]{send("tree");});
            Toolbar->addSeparator();
            for (auto* Box : {content_,capture_,profile_,only_}) {
                Toolbar->addWidget(Box);
                connect(Box,&QCheckBox::toggled,this,[this]{options();});
            }
            Toolbar->addSeparator();
            Toolbar->addAction(tr("실행 취소"),QKeySequence::Undo,this,[this]{send("undo");});
            Toolbar->addAction(tr("다시 실행"),QKeySequence::Redo,this,[this]{send("redo");});
            Toolbar->addAction(tr("전체 복원"),this,[this]{send("restore");});
            Toolbar->addAction(tr("JSON 저장"),this,[this]{save();});
            Toolbar->addAction(tr("연결 해제"),this,[this]{send("detach");});
            auto* SessionMenu=Window->menuBar()->addMenu(tr("검사"));
            for (auto* Action : Toolbar->actions()) {
                if (!Action->text().isEmpty()) SessionMenu->addAction(Action);
            }
            SessionMenu->addSeparator();
            SessionMenu->addAction(tr("JSON에서 속성 불러오기…"),this,[this]{loadChange();});
            SessionMenu->addAction(tr("선택한 값 복사"),this,[this]{
                auto* Item=fields_->currentItem();
                if (Item && Item->parent()) QApplication::clipboard()->setText(Item->text(1));
            });
            auto* Tools=Window->menuBar()->addMenu(tr("도구"));
            Tools->addAction(tr("Signal / Slot · 연결 수"),this,[this]{send("methods");});
            Tools->addAction(tr("Qt 리소스 탐색기"),this,[this]{send("resources",{{"path",":/"}});});
            Tools->addAction(tr("동적 속성 추가…"),this,[this]{dynamicProperty(false);});
            Tools->addAction(tr("선택한 동적 속성 삭제"),this,[this]{dynamicProperty(true);});
            Tools->addSeparator();
            Tools->addAction(tr("변경 내역 매크로 저장…"),this,[this]{save();});
            Tools->addAction(tr("매크로 재생…"),this,[this]{replay();});
            Tools->addAction(tr("변경 내역 C++ 복사"),this,[this]{exportChanges(false);});
            Tools->addAction(tr("QSS 복사"),this,[this]{exportChanges(true);});
            Tools->addAction(tr("마우스 시뮬레이션 · 격리된 버튼"),this,[this]{simulate();});
            auto* View=Window->menuBar()->addMenu(tr("보기"));
            View->addAction(crop_);View->addAction(popup_);
            for (auto* Action:{crop_,popup_}) {
                Action->setCheckable(true);
                connect(Action,&QAction::triggered,this,[this]{options();});
            }
            View->addAction(tr("현재 화면을 비교 기준으로 고정"),this,[this]{
                if (auto S=active()) {S->reference_=S->image_;picture();}
            });
            View->addAction(tr("비교 기준 지우기"),this,[this]{
                if (auto S=active()) {S->reference_={};picture();}
            });
            image_->measure_=[this](QPoint P){
                const auto S=active();
                if (!S || S->source_.isEmpty() || S->pixels_.isNull()) return;
                QPoint Pixel(P.x()*S->pixels_.width()/S->source_.width(),P.y()*S->pixels_.height()/S->source_.height());
                if (S->pixels_.rect().contains(Pixel)) pixel_->setText(QString("%1,%2  %3").arg(P.x()).arg(P.y()).arg(S->pixels_.pixelColor(Pixel).name()));
            };
            Window->statusBar()->addPermanentWidget(pixel_);
            auto* Scheme=View->addMenu(tr("테마"));
            for(auto Mode : {fm::style::ThemeManager::Scheme::System,fm::style::ThemeManager::Scheme::Light,fm::style::ThemeManager::Scheme::Dark}) {
                Scheme->addAction(QStringList{tr("시스템"),tr("라이트"),tr("다크")}.at(int(Mode)),this,[Mode]{
                    fm::style::ThemeManager::instance().setScheme(Mode);
                });
            }
            auto* Body=new QSplitter(Qt::Vertical);
            auto* Main=new QSplitter;
            Body->addWidget(Main);
            auto* Left=new QWidget;
            auto* L=new QVBoxLayout(Left);
            search_->setPlaceholderText(tr("객체 이름 또는 클래스 검색"));
            L->addWidget(search_);
            auto* Filters=new QHBoxLayout;
            Filters->addWidget(widgets_);Filters->addWidget(named_);
            for (auto* Box:{widgets_,named_}) connect(Box,&QCheckBox::toggled,this,[this]{objects();});
            L->addLayout(Filters);
            L->addWidget(tree_,3);
            L->addWidget(logical_,1);
            logical_->setRootIsDecorated(true);
            connect(logical_,&QTreeWidget::itemClicked,this,[this](QTreeWidgetItem* Item){
                sections_->setCurrentIndex(5);
                for(int I=0;I<tabs_->count();++I) if (tabs_->tabText(I)==Item->text(0)) tabs_->setCurrentIndex(I);
            });
            tree_->setRootIsDecorated(true);
            tree_->setIndentation(12);
            Main->addWidget(Left);
            auto* Center=new QWidget;
            auto* C=new QVBoxLayout(Center);
            C->addWidget(title_);
            title_->setTextFormat(Qt::PlainText);
            auto* Scroll=new QScrollArea;
            Scroll->setWidget(image_);
            Scroll->setAlignment(Qt::AlignCenter);
            image_->hover_=[this](qint64 Id){
                if (Id && !items_.contains(Id)) send("tree");
                follow(Id);
            };
            image_->select_=[this](qint64 Id){
                if (const auto S=active()) {
                    const auto Pos=image_->SourcePoint();
                    send("point",{{"frame",S->frame_},{"id",Id},{"mode",mode_->currentIndex()},{"x",Pos.x()},{"y",Pos.y()}});
                }
            };
            connect(track_,&QCheckBox::toggled,this,[this]{follow(image_->Hovered());});
            track_->setToolTip(tr("미리보기 위의 요소를 트리에서 강조합니다. 클릭하면 편집 대상을 선택합니다."));
            C->addWidget(Scroll,1);
            auto* Zoom=new QComboBox;
            Zoom->addItems({tr("창에 맞춤"),"100%","200%","400%"});
            auto* PreviewTools=new QHBoxLayout;
            PreviewTools->addWidget(Zoom,1);
            PreviewTools->addWidget(track_);
            C->addLayout(PreviewTools);
            connect(Zoom,&QComboBox::currentIndexChanged,this,[this](int I){zoom_=I;picture();});
            Main->addWidget(Center);
            auto* Right=new QWidget;
            auto* R=new QVBoxLayout(Right);
            propertySearch_->setPlaceholderText(tr("속성, 값 또는 출처 검색"));
            R->addWidget(propertySearch_);
            sections_->setObjectName("inspectorSections");
            tabs_->setObjectName("gridTabs");
            sections_->setSegmentSize(fm::ui::SegmentedControl::Small);
            sections_->setExpanding(true);
            sections_->setSingleTabStop(true);
            sections_->setCurrentIndex(0);
            R->addWidget(sections_);
            tabs_->setExpanding(false);tabs_->setUsesScrollButtons(true);
            tabs_->addTab("전체");
            for (const auto& Tab:gridTabs_) tabs_->addTab(Tab);
            R->addWidget(tabs_);
            R->addWidget(paint_);
            connect(paint_,&QCheckBox::clicked,this,[this](bool On){
                auto S=active();
                if (!S) return;
                send("set",{{"id",S->selected_},{"key","grid.enabled"},{"expected",On?"false":"true"},{"value",On?"true":"false"}});
            });
            connect(tabs_,&QTabBar::currentChanged,this,[this]{properties();});
            fields_->setRootIsDecorated(true);
            R->addWidget(fields_);
            auto* Edit=new QPushButton(tr("선택한 속성 편집…"));
            auto* Buttons=new QHBoxLayout;
            fm::style::setButtonRole(Edit,fm::style::ButtonRole::Primary);
            Buttons->addWidget(Edit);
            auto* Reset=new QPushButton(tr("선택 속성 복원"));
            Buttons->addWidget(Reset);
            R->addLayout(Buttons);
            connect(Reset,&QPushButton::clicked,this,[this]{
                auto* Item=fields_->currentItem();
                const auto S=active();
                if (!Item || !S) return;
                const auto M=Item->data(0,Qt::UserRole).toJsonObject();
                if (M["edit"].toBool()) send("reset",{{"id",S->selected_},{"key",M["key"]}});
            });
            connect(Edit,&QPushButton::clicked,this,[this]{edit(fields_->currentItem());});
            Main->addWidget(Right);
            Main->setSizes({285,655,430});
            auto* Lower=new QTabWidget;
            Lower->addTab(changes_,tr("변경 내역"));
            Lower->addTab(events_,tr("이벤트 · 포커스"));
            Lower->addTab(rates_,tr("프로파일러"));
            auto* Diagram=new QScrollArea;
            Diagram->setWidget(diagram_);
            Lower->addTab(Diagram,tr("셀 확대 ×2"));
            Lower->addTab(roles_,tr("Role 비교"));
            Lower->addTab(perf_,tr("Delegate 성능"));
            SessionMenu->addAction(tr("측정 초기화"),this,[this]{send("clearRates");});
            auto* Compare=new QScrollArea;
            Compare->setWidget(reference_);
            Lower->addTab(Compare,tr("고정 화면"));
            lower_=Lower;
            auto* Methods=new QWidget;
            auto* ML=new QVBoxLayout(Methods);
            auto* Query=new QLineEdit;
            Query->setPlaceholderText(tr("Signal / Slot 검색"));
            connect(Query,&QLineEdit::textChanged,this,[this](QString Text){InspectorTable::Filter(methods_,Text);});
            ML->addWidget(Query);ML->addWidget(methods_);
            Lower->addTab(Methods,"Signal / Slot");
            auto* Browser=new QWidget;
            auto* BrowserLayout=new QHBoxLayout(Browser);
            auto* Files=new QVBoxLayout;
            auto* Search=new QLineEdit;
            Search->setPlaceholderText(tr("현재 페이지 리소스 검색"));
            connect(Search,&QLineEdit::textChanged,this,[this](QString Text){InspectorTable::Filter(resources_,Text);});
            Files->addWidget(Search);Files->addWidget(resources_);
            BrowserLayout->addLayout(Files,1);BrowserLayout->addWidget(resourceIcon_);
            Lower->addTab(Browser,tr("리소스"));
            connect(resources_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* Item){
                send("resources",{{"path",Item->data(0,Qt::UserRole).toString()},{"offset",Item->data(1,Qt::UserRole).toInt()}});
            });
            Body->addWidget(Lower);
            Body->setSizes({610,190});
            Window->setCentralWidget(Body);
            connect(search_,&QLineEdit::textChanged,this,[this](const QString& V){InspectorTable::Filter(tree_,V);});
            connect(propertySearch_,&QLineEdit::textChanged,this,[this](const QString& V){InspectorTable::Filter(fields_,V);});
            connect(sections_,&fm::ui::SegmentedControl::currentIndexChanged,this,[this]{properties();});
            connect(targets_,&QComboBox::currentIndexChanged,this,[this]{refresh();});
            connect(tree_,&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem* Item){
                auto S=active(); if (!Item || !S) return;
                S->selected_=Item->data(0,Qt::UserRole).toLongLong();
                S->pendingMode_=0;
                S->values_={};S->image_={};properties();picture();
                send("select",{{"id",S->selected_}});
            });
            connect(fields_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* Item){edit(Item);});
            connect(&server_,&QLocalServer::newConnection,this,[this]{accept();});
            refresh();
        }
        ~Impl() override
        {
            for (auto& S : sessions_) if (S->socket_) {
                S->socket_->disconnect(this);
                S->socket_->abort();
            }
        }
        bool Listen()
        {
            server_.setSocketOptions(QLocalServer::UserAccessOption);
            return server_.listen(Endpoint());
        }
    private:
        using Ptr=std::shared_ptr<Session>;
        Window* owner_;
        QLocalServer server_;
        QList<Ptr> sessions_;
        QAction* crop_=new QAction(tr("선택 위젯만 캡처"),owner_);
        QAction* popup_=new QAction(tr("팝업 자동 선택 · 닫힌 뒤 화면 고정"),owner_);
        QLabel* reference_=new QLabel;
        QLabel* pixel_=new QLabel;
        QCheckBox* paint_=new QCheckBox(tr("그리기 미리보기 · 선택 범위에 적용"));
        QCheckBox* widgets_=new QCheckBox(tr("위젯만"));
        QCheckBox* named_=new QCheckBox(tr("이름 없는 객체 숨김"));
        QTreeWidget* logical_=table({tr("Grid 구조"),tr("선택")});
        QTreeWidget* roles_=table({"역할 / 상태","원본","재정의","그리기 결과"});
        QTreeWidget* perf_=table({"Delegate","호출/초","평균 µs","최대 µs","누적 ms","호출"});
        QTabBar* tabs_=new QTabBar;
        QLabel* diagram_=new QLabel;
        const QStringList gridTabs_={"일반","행","컬럼","선택","그리기","모델","Delegate","Geometry","Paint","Model Roles","성능","썸네일","카드"};
        QTabWidget* lower_=nullptr;
        QTreeWidget* methods_=table({"유형","서명","연결 수","선언"});
        QTreeWidget* resources_=table({"경로","크기"});
        QLabel* resourceIcon_=new QLabel;
        QComboBox* mode_=new QComboBox;
        QComboBox* targets_=new QComboBox;
        const QStringList groups_{tr("전체"),tr("글꼴"),"Layout","QSS","Model","Grid","Scintilla"};
        fm::ui::SegmentedControl* sections_=new fm::ui::SegmentedControl(groups_);
        QCheckBox* content_=new QCheckBox(tr("문구"));
        QCheckBox* capture_=new QCheckBox(tr("화면"));
        QCheckBox* profile_=new QCheckBox(tr("측정"));
        QCheckBox* only_=new QCheckBox(tr("선택만"));
        QLineEdit* search_=new QLineEdit;
        QLineEdit* propertySearch_=new QLineEdit;
        QTreeWidget* tree_=table({tr("객체"),tr("클래스")});
        InspectorTable* fields_=table({tr("속성"),tr("값"),tr("출처 / 형식")});
        QTreeWidget* changes_=table({tr("객체"),tr("속성"),tr("원래 값"),tr("변경값")});
        QTreeWidget* events_=table({tr("시각"),tr("이벤트"),tr("객체")});
        QTreeWidget* rates_=table({tr("이벤트"),tr("최근 1초 횟수")});
        QLabel* title_=new QLabel;
        Preview* image_=new Preview;
        QCheckBox* track_=new QCheckBox(tr("트리 따라가기"));
        QHash<qint64,QTreeWidgetItem*> items_;
        QTreeWidgetItem* tracked_=nullptr;
        int zoom_=0;
        Ptr active() const { return sessions_.value(targets_->currentIndex()); }
        void status(const QString& Message) {owner_->statusBar()->showMessage(Message);}
        void send(const QString& Op,QJsonObject Message={})
        {
            const auto S=active(); if(!S || !S->channel_) return;
            if (Op=="select" || Op=="pick") S->frozen_=false;
            if (S->frozen_ && Op!="options" && Op!="tree" && Op!="restore") {status(tr("고정 화면은 읽기 전용입니다."));return;}
            Message["session"]=S->id_;Message["op"]=Op;
            S->channel_->Send(Message);
        }
        void accept()
        {
            while (auto* Socket=server_.nextPendingConnection()) {
                const auto S=std::make_shared<Session>();
                S->file_=Peer(Socket,false,S->pid_);
                const QStringList Products{"HyperCommander.exe","HyperCompare.exe","HyperEditor.exe","hc-plugin-host-x64.exe","hc_inspector_tests.exe"};
                if (!Products.contains(S->file_,Qt::CaseInsensitive) || sessions_.size()>=32) {Socket->abort();Socket->deleteLater();continue;}
                S->socket_=Socket;
                S->channel_=new Channel(Socket);
                QTimer::singleShot(30000,Socket,[S]{if(S->id_.isEmpty() && S->socket_) S->socket_->abort();});
                S->channel_->receive_=[this,S](const QJsonObject& M) {
                    if (S->id_.isEmpty()) {
                        if (M["version"].toInt()!=1 || QUuid(M["session"].toString()).isNull()) { S->socket_->abort();return; }
                        S->parent_=quint32(M["parent"].toInt());
                        const bool Viewer=S->file_.compare("hc-plugin-host-x64.exe",Qt::CaseInsensitive)==0;
                        if (Viewer && !std::any_of(sessions_.cbegin(),sessions_.cend(),[&](const auto& P){
                            return P->pid_==S->parent_ && P->file_.compare("HyperCommander.exe",Qt::CaseInsensitive)==0;
                        })) {S->socket_->abort();return;}
                        S->id_=M["session"].toString();
                        S->name_=(Viewer?QString("HyperViewer"):QFileInfo(S->file_).baseName())+" · "+QString::number(S->pid_);
                        sessions_.append(S);targets_->addItem(S->name_);
                        targets_->setCurrentIndex(sessions_.size()-1);
                        S->channel_->Send({{"op","attach"},{"session",S->id_},{"content",S->content_},{"capture",S->capture_}});
                        owner_->showNormal();owner_->raise();
                    } else if(M["session"].toString()==S->id_) receive(S,M);
                };
                connect(Socket,&QLocalSocket::disconnected,this,[this,S]{
                    const int Index=int(sessions_.indexOf(S));
                    if (Index>=0) {
                        sessions_.removeAt(Index);
                        targets_->removeItem(Index);
                        refresh();
                        const auto Remaining=sessions_;
                        for(auto& Child:Remaining) if(Child->parent_==S->pid_ && Child->socket_) Child->socket_->disconnectFromServer();
                    }
                    S->socket_->deleteLater();
                });
            }
        }
        void receive(const Ptr& S,const QJsonObject& Msg)
        {
            const bool Current=active()==S;
            if (Msg.contains("content") && Msg["content"].toBool()!=S->content_) return;
            if (Msg.contains("capture") && Msg["capture"].toBool()!=S->capture_) return;
            if (Current && Msg.contains("methods")) {
                methods_->clear();
                for (auto V:Msg["methods"].toArray()) {
                    QStringList Row;
                    for (auto Part:V.toArray()) Row.append(Part.toString());
                    new QTreeWidgetItem(methods_,Row);
                }
                lower_->setCurrentIndex(lower_->count()-2);
            }
            if (Current && Msg.contains("resources")) {
                lower_->setCurrentIndex(lower_->count()-1);
                resources_->clear();resourceIcon_->clear();
                const auto Path=Msg["path"].toString();
                const int Offset=Msg["offset"].toInt();
                auto Add=[this](QString Label,QString Location,QString Size={},int Skip=0){
                    auto* Row=new QTreeWidgetItem(resources_,QStringList{Label,Size});
                    Row->setData(0,Qt::UserRole,Location);Row->setData(1,Qt::UserRole,Skip);
                };
                if (Path!=":/") Add("..",QFileInfo(Path).path());
                if (Offset) Add(tr("이전 페이지"),Path,qMax(0,Offset-256)==0?"1":"",qMax(0,Offset-256));
                for (auto V:Msg["resources"].toArray()) {
                    const auto A=V.toArray();
                    Add(A[0].toString(),A[0].toString(),A[1].toBool()?tr("폴더"):QString::number(A[2].toInteger()));
                }
                if (Offset+256<Msg["total"].toInt()) Add(tr("다음 페이지"),Path,{},Offset+256);
            }
            if (Current && Msg.contains("resourceImage")) {
                QPixmap Pic;
                if (Pic.loadFromData(QByteArray::fromBase64(Msg["resourceImage"].toString().toLatin1()),"PNG")) resourceIcon_->setPixmap(Pic);
                else resourceIcon_->setText(tr("미리보기 없음"));
            }
            if (Msg["frozen"].toBool()) {S->frozen_=true;if (Current) {picture();properties();}}
            if (Current && Msg.contains("notice")) status(Msg["notice"].toString());
            if (Msg.contains("picked")) {
                S->frozen_=false;S->selected_=Msg["picked"].toInteger();
                S->pendingMode_=Msg["mode"].toInt();
            }
            if (Msg.contains("tree")) { S->tree_=Msg["tree"].toArray();if(Current) objects(); }
            if (Msg.contains("values") && (Msg["id"].toInteger()==S->selected_ || !Msg["alive"].toBool())) {
                const auto Values=Msg["values"].toArray();
                const bool Picked=S->pendingMode_>=0;
                if (Picked || S->values_!=Values) {
                    S->values_=Values;
                    if (Current) properties(Picked);
                    S->pendingMode_=-1;
                }
                if (Msg.contains("png")) {
                    S->frame_=Msg["frame"].toInteger();
                    S->source_=QSize(Msg["width"].toInt(),Msg["height"].toInt());
                    S->regions_=Msg["regions"].toArray();
                    S->image_=QPixmap();
                    if (S->capture_) S->image_.loadFromData(QByteArray::fromBase64(Msg["png"].toString().toLatin1()),"PNG");
                    S->pixels_=S->image_.toImage();
                    if(Current) picture();
                }
            }
            if (Msg.contains("changes")) {
                S->changes_=Msg["changes"].toArray();
                if(Current) {
                    history();
                    if (!Msg["ok"].toBool()) properties();
                    status(Msg["ok"].toBool()?tr("처리 완료"):tr("값이 바뀌었거나 복원할 수 없습니다. 현재 값을 확인하세요."));
                }
            }
            if (Msg.contains("events")) {
                for (const auto& V : Msg["events"].toArray()) S->events_.append(V);
                while(S->events_.size()>500)S->events_.removeFirst();
                if (Current) {
                    showEvents();
                    if(Msg["late"].toInt()>50)status(tr("GUI 갱신 지연 %1 ms").arg(Msg["late"].toInt()));
                }
            }
            if (Msg.contains("rates")) {
                S->rates_=Msg["rates"].toObject();
                if(Current) showRates();
            }
        }
        void options()
        {
            auto S=active();if(!S)return;
            capture_->setEnabled(content_->isChecked());
            if(!content_->isChecked()) {
                QSignalBlocker Block(capture_);capture_->setChecked(false);
            }
            S->capture_=capture_->isChecked();S->content_=content_->isChecked();
            S->profile_=profile_->isChecked();S->only_=only_->isChecked();
            S->crop_=crop_->isChecked();S->popup_=popup_->isChecked();
            if (!S->popup_ || !S->capture_) S->frozen_=false;
            if(!S->capture_){S->pixels_={};S->reference_={};S->image_={};S->regions_={};picture();}
            if(!S->content_){S->changes_={};S->values_={};properties();history();}
            send("options",{{"content",S->content_},{"capture",S->capture_},{"crop",S->crop_},{"popup",S->popup_},{"profile",S->profile_},{"only",S->only_}});
        }
        void refresh()
        {
            auto S=active();
            QSignalBlocker A(content_),B(capture_),C(profile_),D(only_);
            popup_->setChecked(S && S->popup_);crop_->setChecked(S && S->crop_);
            content_->setChecked(!S || S->content_);capture_->setChecked(!S || S->capture_);
            content_->setEnabled(bool(S));
            profile_->setChecked(S && S->profile_);only_->setChecked(!S || S->only_);
            capture_->setEnabled(S && S->content_);
            status(S?tr("연결됨 · %1").arg(S->name_):tr("등록 대기 · 로컬 설치본의 대상 창에서 Ctrl+Alt+Shift+I를 누르세요."));
            methods_->clear();resources_->clear();resourceIcon_->clear();
            objects();properties(true);picture();history();showEvents();showRates();
        }
        void follow(qint64 Id)
        {
            auto* Item=track_->isChecked()?items_.value(Id):nullptr;
            if (tracked_==Item) return;
            if (tracked_) for(int I=0;I<tree_->columnCount();++I) tracked_->setBackground(I,{});
            tracked_=Item;
            if (!Item) return;
            for(auto* Parent=Item->parent();Parent;Parent=Parent->parent()) Parent->setExpanded(true);
            auto Color=tree_->palette().highlight().color();
            Color.setAlpha(85);
            for(int I=0;I<tree_->columnCount();++I) Item->setBackground(I,Color);
            tree_->scrollToItem(Item,QAbstractItemView::EnsureVisible);
        }
        void objects()
        {
            const QSignalBlocker Block(tree_);
            tracked_=nullptr;items_.clear();
            tree_->clear();
            auto S=active();if(!S)return;
            auto& Items=items_;
            QHash<qint64,QTreeWidgetItem*> Parents;
            for(const auto& V:S->tree_) {
                const auto M=V.toObject();
                auto* Parent=Parents.value(M["parent"].toInteger());
                auto& Node=Parents[M["id"].toInteger()];
                Node=Parent;
                if ((widgets_->isChecked() && !M["widget"].toBool()) || (named_->isChecked() && M["name"].toString().isEmpty())) continue;
                const auto Name=M["name"].toString(), Class=M["class"].toString();
                auto* Row=new QTreeWidgetItem(QStringList{Name.isEmpty()?Class:Name,Class});
                Node=Row;
                if(Parent)Parent->addChild(Row);else tree_->addTopLevelItem(Row);
                const auto Id=M["id"].toInteger();
                Row->setData(0,Qt::UserRole,Id);Items.insert(Id,Row);
                if(!M["visible"].toBool())Row->setForeground(0,owner_->palette().brush(QPalette::Disabled,QPalette::Text));
            }
            tree_->expandToDepth(1);InspectorTable::Filter(tree_,search_->text());
            if(auto* Current=Items.value(S->selected_)) {tree_->setCurrentItem(Current);tree_->scrollToItem(Current);}
            follow(image_->Hovered());
        }
        void gridDetails(const QJsonArray& Values,bool Picked,int Mode)
        {
            QHash<QString,QString> Data;
            perf_->clear();roles_->clear();
            for (auto V:Values) {
                const auto M=V.toObject();
                const auto Group=M["group"].toString();
                if (!Group.startsWith("Grid")) continue;
                auto Key=M["key"].toString(),Value=M["value"].toString();
                Data[Key]=Value;
                if (Group=="Grid · 성능") {
                    QStringList Row{Key};
                    auto Numbers=QRegularExpression("[0-9.]+").globalMatch(Value);
                    while (Numbers.hasNext()) Row<<Numbers.next().captured();
                    new QTreeWidgetItem(perf_,Row);
                }
            }
            // A pick and its property snapshot arrive separately. Only classify
            // the matching snapshot, never the preceding widget's tab list.
            const QSignalBlocker BlockTabs(tabs_);
            if (Picked) {
                const QSignalBlocker BlockSections(sections_);
                const bool Editor=std::any_of(Values.begin(),Values.end(),[](auto V){
                    return V.toObject()["group"].toString().startsWith("Scintilla");
                });
                sections_->setCurrentIndex(Editor?6:Data.isEmpty()?0:5);
                tabs_->setCurrentIndex(0);
            }
            tabs_->setVisible(sections_->currentIndex()==5);
            for (int I=1;I<tabs_->count();++I) {
                const auto Label=tabs_->tabText(I);
                const bool Supported=I==1 || I==11 || std::any_of(Values.begin(),Values.end(),[Label](auto V){
                    return V.toObject()["group"].toString()=="Grid · "+Label;
                });
                tabs_->setTabVisible(I,Supported);
            }
            if (Picked && sections_->currentIndex()==5 && Mode>0) {
                const int Tab=QList<int>{0,1,2,3,10,7,9}.value(Mode);
                if (tabs_->isTabVisible(Tab)) tabs_->setCurrentIndex(Tab);
            }
            paint_->setVisible(sections_->currentIndex()==5 && Data.contains("grid.enabled"));
            paint_->setEnabled(active() && !active()->frozen_);
            paint_->setChecked(Data.value("grid.enabled")=="true");
            logical_->setVisible(!Data.isEmpty());
            logical_->clear();diagram_->clear();
            if (Data.isEmpty()) return;
            const auto Compare=[&](QString Role,QString Key,QString Result) {
                const auto Override=Data.value("grid."+Key);
                const auto Applied=Data.value("grid.enabled")=="true";
                new QTreeWidgetItem(roles_,QStringList{Role,Data.value(Role,"—"),Applied?Override:tr("비활성"),Data.value(Result,"—")});
            };
            Compare("FontRole","font","paintFont");
            Compare("ForegroundRole","foreground","foreground");
            Compare("TextAlignmentRole","alignment","alignment");
            Compare("NowPlayingRole","playing","effective.playing");
            Compare("ClipboardCutRole","cut","effective.cut");
            Compare("FileEffectsRole","drawEffects","effective.effects");
            for (auto Key:QStringList{"hidden","marked","focus","active"}) Compare("original."+Key,Key,"effective."+Key);
            auto* Root=new QTreeWidgetItem(logical_,QStringList{Data.value("view"),Data.value("owner")});
            auto* Delegate=new QTreeWidgetItem(Root,QStringList{"Delegate",Data.value("presentation")});
            for (const auto& Tab:gridTabs_) {
                if (Tab=="Delegate") continue;
                const auto N=gridTabs_.indexOf(Tab);
                if (!tabs_->isTabVisible(int(N)+1)) continue;
                new QTreeWidgetItem(N>=7 && N<=10?Delegate:Root,QStringList{Tab,Data.value(Tab=="컬럼"?"columnId":Tab=="행"?"pickedCell":"")});
            }
            logical_->expandAll();
            const auto Rect=[&](QString Key) {
                const auto Parts=Data.value(Key).split(QRegularExpression("[,·×]"));
                if (Parts.size()!=4) return QRect();
                return QRect(Parts[0].toInt(),Parts[1].toInt(),Parts[2].toInt(),Parts[3].toInt());
            };
            const auto Cell=Rect("cellRect");
            if (!Cell.isValid() || Cell.width()>4096 || Cell.height()>1024) return;
            QPixmap Pic(qMax(560,Cell.width()*2+30),Cell.height()*2+60); Pic.fill(owner_->palette().base().color());
            QPainter P(&Pic);
            int X=10;
            for (auto Key:{"cellRect","contentRect","textRect","iconRect","baseline"}) {
                P.setPen(QColor(QStringList{"#308bff","#b161f7","#20c477","#ff9724","#f6344c"}.at((X-10)/110)));
                P.drawText(X,18,Key); X+=110;
                auto R=Rect(Key);
                if (R.isValid()) P.drawRect(QRect((R.topLeft()-Cell.topLeft())*2+QPoint(10,30),R.size()*2));
                else if (QString(Key)=="baseline" && Data.contains(Key)) {
                    int Y=30+(Data[Key].toInt()-Cell.y())*2;
                    P.drawLine(10,Y,10+Cell.width()*2,Y);
                }
            }
            P.end();diagram_->setPixmap(Pic);diagram_->resize(Pic.size());
        }
        void properties(bool Picked=false)
        {
            const auto S=active();
            gridDetails(S?S->values_:QJsonArray{},Picked,S?S->pendingMode_:-1);
            QJsonArray Rows;
            if (S) for(const auto& V:S->values_) {
                const auto M=V.toObject();const auto Group=M["group"].toString();
                if (sections_->currentIndex() && !Group.startsWith(groups_.value(sections_->currentIndex())))continue;
                if (sections_->currentIndex()==5 && tabs_->currentIndex()>0 &&
                    (Group=="Grid"?QString("일반"):Group.section(" · ",1))!=tabs_->tabText(tabs_->currentIndex())) continue;
                Rows.append(M);
            }
            fields_->UpdateProperties(Rows,propertySearch_->text());
        }
        void edit(QTreeWidgetItem* Item)
        {
            const auto S=active();if(!Item || !S)return;
            const auto Id=S->selected_;
            const auto M=Item->data(0,Qt::UserRole).toJsonObject();
            if (S->frozen_) {status(tr("고정 화면은 읽기 전용입니다."));return;}
            if (!M["edit"].toBool()) {status(tr("읽기 전용 속성입니다."));return;}
            const auto Key=M["key"].toString(), Before=M["value"].toString(), Type=M["type"].toString();
            bool Ok=false;
            QString Next;
            if (!M["choices"].toArray().isEmpty()) {
                const auto Items=M["choices"].toVariant().toStringList();
                const auto Choice=QInputDialog::getItem(owner_,tr("속성 편집"),Key,Items,Before.toInt(),false,&Ok);
                Next=QString::number(Items.indexOf(Choice));
            } else if(Type=="QColor") {
                const auto Color=QColorDialog::getColor(QColor(Before),owner_,Key,QColorDialog::ShowAlphaChannel|QColorDialog::DontUseNativeDialog);
                Ok=Color.isValid();Next=Color.name(QColor::HexArgb);
            } else if(Type=="QFont") {
                QFont Font;Font.fromString(Before);
                Next=QFontDialog::getFont(&Ok,Font,owner_,Key,QFontDialog::DontUseNativeDialog).toString();
            } else if(Type=="int") {
                Next=QString::number(hc::ui::InputDialog::getInt(owner_,tr("속성 편집"),Key,Before.toInt(),M["min"].toInt(),M["max"].toInt(),1,&Ok));
            } else if(Type=="bool") {
                Next=Before=="true"?"false":"true";Ok=true;
            } else if (Key=="styleSheet") {
                Next=QInputDialog::getMultiLineText(owner_,tr("스타일시트 편집"),Key,Before,&Ok);
            } else Next=hc::ui::InputDialog::getText(owner_,tr("속성 편집"),Key,QLineEdit::Normal,Before,&Ok);
            if(Ok && active()==S && S->selected_==Id && Next!=Before)
                send("set",{{"id",Id},{"key",Key},{"expected",Before},{"value",Next}});
        }
        void picture()
        {
            const auto S=active();
            reference_->clear();pixel_->clear();
            if (S && !S->reference_.isNull()) {reference_->setPixmap(S->reference_);reference_->adjustSize();}
            title_->setText(S?S->name_+(S->frozen_?tr(" · 팝업 고정 · 읽기 전용"):QString()):tr("연결된 앱 없음"));
            track_->setEnabled(S && !S->image_.isNull());
            if(!S || S->image_.isNull()) {
                image_->Reset();
                image_->setText(!S?tr("HyperCommander · HyperEditor · HyperCompare\n\n로컬 설치본에서 Ctrl+Alt+Shift+I로 연결하세요.\nViewer는 부모 HC를 먼저 연결하세요."):
                    tr("대상에서 요소를 선택하세요.\n문구와 화면을 켜면 캡처 가능한 창을 표시합니다."));
                image_->adjustSize();return;
            }
            const auto Size=zoom_?S->image_.size()*(1<<(zoom_-1)):image_->parentWidget()->size();
            image_->SetFrame(S->image_.scaled(Size,Qt::KeepAspectRatio,Qt::SmoothTransformation),S->source_,S->regions_);
        }
        void history()
        {
            changes_->clear();auto S=active();if(!S)return;
            for(const auto& V:S->changes_) {
                const auto M=V.toObject();
                new QTreeWidgetItem(changes_,QStringList{M["object"].toString(),M["property"].toString(),
                    S->content_?M["before"].toString():"•••",S->content_?M["after"].toString():"•••"});
            }
        }
        void showEvents()
        {
            events_->clear();auto S=active();if(!S)return;
            for(const auto& V:S->events_) {
                const auto M=V.toObject();
                new QTreeWidgetItem(events_,QStringList{M["time"].toString(),eventName(M["type"].toInt()),M["object"].toString()});
            }
            events_->scrollToBottom();
        }
        void showRates()
        {
            rates_->clear();auto S=active();if(!S)return;
            for(auto It=S->rates_.begin();It!=S->rates_.end();++It)
                new QTreeWidgetItem(rates_,QStringList{eventName(It.key().toInt()),QString::number(It.value().toInt())});
        }
        void simulate()
        {
            QDialog D(owner_);
            D.setWindowTitle(tr("마우스 시뮬레이션 · 제품에 전달하지 않음"));
            auto* L=new QVBoxLayout(&D);
            auto* Test=new QPushButton(tr("테스트 버튼"));
            if (auto S=active()) for (auto V:S->values_) {
                const auto M=V.toObject();
                if (M["key"]=="text" && S->content_) Test->setText(M["value"].toString());
                if (M["key"]=="font.preview") {QFont F;F.fromString(M["value"].toString());Test->setFont(F);}
            }
            Test->setCheckable(true);L->addWidget(Test);
            auto* Log=new QLabel;
            L->addWidget(Log);
            for (auto Type:{QEvent::MouseMove,QEvent::MouseButtonPress,QEvent::MouseButtonRelease,QEvent::MouseButtonDblClick}) {
                auto* B=new QPushButton(eventName(Type));
                L->addWidget(B);
                connect(B,&QPushButton::clicked,&D,[=]{
                    const auto P=Test->rect().center();
                    const auto Button=Type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton;
                    QMouseEvent Event(Type,P,Test->mapToGlobal(P),Button,Type==QEvent::MouseButtonRelease?Qt::NoButton:Button,Qt::NoModifier);
                    QApplication::sendEvent(Test,&Event);
                    Log->setText(QString("%1 · down %2 · checked %3").arg(eventName(Type)).arg(Test->isDown()).arg(Test->isChecked()));
                });
            }
            D.exec();
        }
        void dynamicProperty(bool Remove)
        {
            const auto S=active();
            if (!S || !S->selected_ || !S->content_) {status(tr("문구 공개 후 객체를 선택하세요."));return;}
            const auto Id=S->selected_;
            QJsonObject Request{{"id",Id}};
            if (Remove) {
                auto* Row=fields_->currentItem();
                if (!Row || !Row->text(0).startsWith("dynamic.preview_")) {status(tr("preview_ 속성을 선택하세요."));return;}
                const auto M=Row->data(0,Qt::UserRole).toJsonObject();
                Request["name"]=Row->text(0).mid(8);
                Request["before"]=M["type"]=="int"?QJsonValue(Row->text(1).toInt()):
                    M["type"]=="bool"?QJsonValue(Row->text(1)=="true"):QJsonValue(Row->text(1));
            } else {
                bool Ok=false;
                const auto Name=QInputDialog::getText(owner_,tr("동적 속성"),tr("이름 · 영문, 숫자, 밑줄"),QLineEdit::Normal,"preview_",&Ok);
                if (!Ok) return;
                Request["name"]=Name;
                const auto Type=QInputDialog::getItem(owner_,Name,tr("형식"),{"QString","int","bool"},0,false,&Ok);
                if (!Ok) return;
                if (Type=="int") Request["value"]=QInputDialog::getInt(owner_,Name,tr("값"),0,-1000000,1000000,1,&Ok);
                else if (Type=="bool") Request["value"]=QInputDialog::getItem(owner_,Name,tr("값"),{"true","false"},0,false,&Ok)=="true";
                else Request["value"]=QInputDialog::getText(owner_,Name,tr("값"),QLineEdit::Normal,{},&Ok);
                if (!Ok) return;
            }
            if (active()==S && Id==S->selected_) send("dynamic",Request);
        }
        void replay()
        {
            const auto S=active();
            if (!S || !S->content_) {status(tr("문구 공개를 켜세요."));return;}
            QFile File(QFileDialog::getOpenFileName(owner_,tr("매크로 재생"),{},"JSON (*.json)"));
            if (!File.open(QIODevice::ReadOnly) || File.size()>256*1024) return;
            const auto Root=QJsonDocument::fromJson(File.readAll()).object();
            const auto Rows=Root["changes"].toArray();
            if (Root["target"]!=S->file_ || Root["version"].toInt()!=1 || Rows.isEmpty() || Rows.size()>64) {
                status(tr("같은 앱에서 기록한 1~64건의 변경이 필요합니다."));return;
            }
            QMessageBox Ask(QMessageBox::Question,tr("변경 재생"),tr("%1건을 순서대로 적용할까요?").arg(Rows.size()),QMessageBox::Ok|QMessageBox::Cancel,owner_);
            Ask.setDetailedText(QString::fromUtf8(QJsonDocument(Rows).toJson()));
            Ask.setDefaultButton(QMessageBox::Cancel);
            if (Ask.exec()==QMessageBox::Ok && active()==S && S->content_) send("replay",{{"rows",Rows}});
        }
        void exportChanges(bool Qss)
        {
            const auto S=active();
            if (!S || !S->content_) {status(tr("문구 공개를 켜세요."));return;}
            QStringList Lines;
            auto Literal=[](QString Text)->QString{
                if (!Text.contains('"') && !Text.contains('\\') && !Text.contains('\n') && !Text.contains('\r') && !Text.contains('%') && !Text.contains(QChar::Null))
                    return "QStringLiteral(\""+Text+"\")";
                return "QString::fromUtf8(QByteArray::fromBase64(\""+QString::fromLatin1(Text.toUtf8().toBase64())+"\"))";
            };
            for (auto V:S->changes_) {
                const auto R=V.toObject();
                const auto Key=R["property"].toString();
                if (Qss) {
                    if (Key=="styleSheet") Lines<<R["after"].toString();
                    continue;
                }
                if (Key.startsWith("dynamic.")) {
                    const auto Argument=[&](const QJsonValue& V){
                        if (V.isBool()) return V.toBool()?QString("true"):QString("false");
                        if (V.isDouble()) return QString::number(V.toInt());
                        if (V.isString()) return Literal(V.toString());
                        return QString("QVariant{}");
                    };
                    Lines<<QString("if (auto *target = root->findChild<QObject *>(%1)) edits.Dynamic(target, %2, %3, %4);")
                        .arg(Literal(R["object"].toString()),Literal(Key.mid(8)),Argument(R["dynamicAfter"]),Argument(R["dynamicBefore"]));
                    continue;
                }
                Lines<<QString("if (auto *target = root->findChild<QObject *>(%1)) edits.Set(target, %2, %3, %4, true);")
                    .arg(Literal(R["object"].toString()),Literal(Key),Literal(R["before"].toString()),Literal(R["after"].toString()));
            }
            if (Lines.isEmpty()) {status(tr("복사할 변경이 없습니다."));return;}
            if (!Qss) Lines.prepend("// QObject *root, unique objectName, HyperInspector/properties.hpp\nhc::inspector::Changes edits;");
            QApplication::clipboard()->setText(Lines.join('\n'));
            status(tr("클립보드에 복사했습니다."));
        }
        void loadChange()
        {
            const auto S=active();
            if (!S || !S->content_ || !S->selected_) {
                status(tr("문구 공개를 켜고 대상 객체를 선택하세요."));
                return;
            }
            const auto Id=S->selected_;
            QString Name,Class;
            int Matches=0;
            for(const auto& Value:S->tree_) {
                const auto Node=Value.toObject();
                if (Node["id"].toInteger()!=Id) continue;
                Class=Node["class"].toString();
                Name=Node["name"].toString();
            }
            for(const auto& Value:S->tree_) {
                const auto Node=Value.toObject();
                if (Node["class"].toString()==Class && Node["name"].toString()==Name) ++Matches;
            }
            if (Name.isEmpty() || Matches!=1 || S->tree_.size()>=1500) {
                status(tr("고유한 objectName이 있는 객체를 선택하세요."));
                return;
            }
            const auto Path=QFileDialog::getOpenFileName(owner_,tr("변경 내역 불러오기"),{},"JSON (*.json)");
            if (Path.isEmpty()) return;
            QFile File(Path);
            if (!File.open(QIODevice::ReadOnly) || File.size()>1048576) {
                status(tr("1 MiB 이하의 JSON 파일만 지원합니다."));
                return;
            }
            const auto Root=QJsonDocument::fromJson(File.read(1048576)).object();
            const auto Changes=Root["changes"].toArray();
            if (Root["version"].toInt()!=1 || Root["target"].toString()!=S->file_ || Changes.size()>64) {
                status(tr("대상 앱 또는 형식이 일치하지 않습니다."));
                return;
            }
            QStringList Choices;
            QList<QJsonObject> Eligible;
            for (const auto& Value:Changes) {
                const auto Row=Value.toObject();
                const auto Key=Row["property"].toString();
                if (Row["class"].toString()!=Class || Row["object"].toString()!=Name ||
                    !Row["after"].isString() || Row["after"].toString().size()>2048 ||
                    Key.startsWith("grid.") || Key.startsWith("style[")) continue;
                for (const auto& V:S->values_) {
                    const auto Prop=V.toObject();
                    if (!Prop["edit"].toBool() || Prop["key"]!=Row["property"] ||
                        Prop["type"]!=Row["type"] || Prop["value"]!=Row["before"]) continue;
                    Choices.append(QString("%1. %2 · %3 → %4").arg(Choices.size()+1).arg(Key,
                        Row["before"].toString().left(80),Row["after"].toString().left(80)));
                    Eligible.append(Row);
                }
            }
            if (Eligible.isEmpty()) {
                status(tr("객체·형식·원래 값이 일치하는 편집 가능 속성이 없습니다."));
                return;
            }
            bool Ok=false;
            const auto Choice=hc::ui::InputDialog::getItem(owner_,tr("변경 미리보기"),
                tr("%1에 적용할 한 항목을 고르세요.").arg(Name.toHtmlEscaped()),Choices,0,false,&Ok);
            const auto Index=Choices.indexOf(Choice);
            if (!Ok || Index<0 || active()!=S || S->selected_!=Id || !S->content_) return;
            const auto Row=Eligible.at(Index);
            send("set",{{"id",Id},{"key",Row["property"]},{"expected",Row["before"]},{"value",Row["after"]}});
        }
        void save()
        {
            const auto S=active();
            if(!S || !S->content_) {status(tr("변경값을 내보내려면 문구 공개를 켜세요."));return;}
            const auto Path=QFileDialog::getSaveFileName(owner_,tr("세션 변경 저장"),"HyperInspector.json","JSON (*.json)");
            if(Path.isEmpty())return;
            QSaveFile File(Path);
            const auto Bytes=QJsonDocument(QJsonObject{{"version",1},{"target",S->file_},{"changes",S->changes_}}).toJson();
            if(!File.open(QIODevice::WriteOnly) || File.write(Bytes)!=Bytes.size() || !File.commit())status(File.errorString());
            else status(tr("변경 내역을 저장했습니다."));
        }
    };

    Window::Window(QWidget* Parent) : QMainWindow(Parent),impl_(std::make_unique<Impl>(this)) {}
    Window::~Window() = default;
    bool Window::Listen(){return impl_->Listen();}
}
