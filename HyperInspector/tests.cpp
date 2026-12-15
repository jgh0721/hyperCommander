#include "stdafx.h"
#include "gridAdapter.hpp"
#include "inspectorTable.hpp"
#include "preview.hpp"
#include "properties.hpp"

/// 모듈
#include "channel.hpp"
#include "probe.hpp"
#include "window.hpp"

/// 외부 라이브러리
#include <ScintillaEditBase.h>
#include <Scintilla.h>
#include <fmstyle/StyleProps.h>
#include <fmwidgets/SegmentedControl.h>
#ifdef HC_INSPECTOR_TEST_GRID
#include <QtitanGrid.h>
#include <QtnGridTreeView.h>
#endif

/// 플랫폼/프레임워크 헤더파일
#include <QtTest>

using namespace hc::inspector;

class InspectorTests final : public QObject
{
    Q_OBJECT
private slots:
    void sectionSwitch()
    {
        if (!qEnvironmentVariableIsSet("HC_INSPECTOR_INTERACTIVE")) QSKIP("Requires interactive desktop");
        hc::inspector::Window Inspector;
        QVERIFY(Inspector.Listen());
        auto* Sections=Inspector.findChild<fm::ui::SegmentedControl*>("inspectorSections");
        auto* Tabs=Inspector.findChild<QTabBar*>("gridTabs");
        QVERIFY(Sections && Tabs);
        QLocalSocket Socket;
        Channel Client(&Socket);
        bool Attached=false;
        Client.receive_=[&](QJsonObject M){if (M["op"]=="attach") Attached=true;};
        Socket.connectToServer(Endpoint());
        QTRY_COMPARE(Socket.state(),QLocalSocket::ConnectedState);
        const auto Session=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(Client.Send({{"session",Session},{"version",1}}));
        QTRY_VERIFY(Attached);
        const auto Values=[&](int Id,QString Group,int Value){
            const auto Row=Field{Group,"test","fixture",Value}.Describe();
            return Client.Send({{"session",Session},{"id",Id},{"alive",true},{"values",QJsonArray{Row}}});
        };
        const auto Pick=[&](int Id,QString Group,int Mode=0){
            return Client.Send({{"session",Session},{"picked",Id},{"mode",Mode}}) && Values(Id,Group,1);
        };
        QVERIFY(Pick(1,"Grid · Model Roles",4));
        QTRY_COMPARE(Sections->currentIndex(),5);
        QCOMPARE(Tabs->tabText(Tabs->currentIndex()),QString("Model Roles"));
        QVERIFY(Pick(2,"QWidget"));
        QTRY_COMPARE(Sections->currentIndex(),0);
        QCOMPARE(Tabs->currentIndex(),0);
        QVERIFY(Tabs->isHidden());
        QVERIFY(Pick(1,"Grid · Model Roles",4));
        QTRY_COMPARE(Sections->currentIndex(),5);
        QVERIFY(Pick(3,"Scintilla · 위치"));
        QTRY_COMPARE(Sections->currentIndex(),6);
        QCOMPARE(Tabs->currentIndex(),0);
        Sections->setCurrentIndex(1);
        QVERIFY(Values(3,"Scintilla · 위치",2));
        QTest::qWait(100);
        QCOMPARE(Sections->currentIndex(),1);
        QVERIFY(Pick(3,"Scintilla · 위치"));
        QTRY_COMPARE(Sections->currentIndex(),6);
    }
    void interactive()
    {
        if (!qEnvironmentVariableIsSet("HC_INSPECTOR_INTERACTIVE")) QSKIP("Requires interactive desktop");
        QVERIFY(AllowedProcess());
        struct TrackedDialog : QDialog {
            using QDialog::QDialog;
            int captures_=0;
            void paintEvent(QPaintEvent* Event) override
            {
                if (sharedPainter()) ++captures_;
                QDialog::paintEvent(Event);
            }
        };
        TrackedDialog Dialog;
        QPushButton Button("이름 바꾸기",&Dialog);
        Dialog.show();
        auto* Probe=Install(&Dialog);
        auto Hotkey=[&] {
            QTest::keyClick(&Button,Qt::Key_I,Qt::ControlModifier|Qt::AltModifier|Qt::ShiftModifier);
        };
        QTimer Accept;
        bool DefaultYes=false;
        connect(&Accept,&QTimer::timeout,&Dialog,[&]{
            if (auto* Box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                DefaultYes=Box->defaultButton()==Box->button(QMessageBox::Yes)
                    && fm::style::buttonRole(Box->defaultButton())==fm::style::ButtonRole::Primary
                    && fm::style::buttonRole(Box->button(QMessageBox::No))!=fm::style::ButtonRole::Primary;
                QTest::keyClick(Box,Qt::Key_Return);
            }
        });
        Accept.start(100);
        Hotkey();
        QTRY_VERIFY_WITH_TIMEOUT(Probe->findChild<QLocalSocket*>() &&
            Probe->findChild<QLocalSocket*>()->state()==QLocalSocket::ConnectedState,10000);
        QVERIFY(DefaultYes);
        // The real Inspector negotiates content and capture on attachment.
        QTRY_VERIFY_WITH_TIMEOUT(Dialog.captures_>0,5000);
        TrackedDialog Child(&Dialog);
        Child.setWindowModality(Qt::WindowModal);
        Child.show();
        QTRY_VERIFY_WITH_TIMEOUT(Child.captures_>0,3000);
        {
            TrackedDialog Nested(&Child);
            Nested.show();
            QTRY_VERIFY_WITH_TIMEOUT(Nested.captures_>0,3000);
        }
        const int Previous=Child.captures_;
        QTRY_VERIFY_WITH_TIMEOUT(Child.captures_>Previous,3000);
        Child.hide();
        const int Main=Dialog.captures_;
        QTRY_VERIFY_WITH_TIMEOUT(Dialog.captures_>Main,3000);
        TrackedDialog Protected(&Dialog);
        QLineEdit Password(&Protected);
        Password.setEchoMode(QLineEdit::Password);
        Protected.show();
        QTest::qWait(750);
        QCOMPARE(Protected.captures_,0);
        Password.hide();
        QTRY_VERIFY_WITH_TIMEOUT(Protected.captures_>0,3000);
        Protected.close();
        QTest::qWait(350);
        Hotkey();
        QTest::qWait(100);
        QTest::mouseClick(&Button,Qt::LeftButton);
        QTRY_VERIFY(Button.findChild<QWidget*>("hc.inspector.overlay"));
        delete Probe;
        QVERIFY(!Button.findChild<QWidget*>("hc.inspector.overlay"));
    }
    void previewHitTest()
    {
        Preview Canvas;
        qint64 Hovered=0,Clicked=0;
        Canvas.hover_=[&](qint64 Id){Hovered=Id;};
        Canvas.select_=[&](qint64 Id){Clicked=Id;};
        const QJsonArray Areas{QJsonArray{1,0,0,400,200},QJsonArray{2,100,50,100,100},
            QJsonArray{3,150,50,100,100}};
        for(int Width:{200,400,800,1600}) {
            QPixmap Pixmap(Width,Width/2);
            Pixmap.fill(Qt::white);
            Canvas.SetFrame(Pixmap,{400,200},Areas);
            auto Move=[&](QPointF Pos){
                QMouseEvent Event(QEvent::MouseMove,Pos,Pos,Qt::NoButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(&Canvas,&Event);
            };
            Move({10,10});
            QCOMPARE(Hovered,1);
            Move({Width*0.3,Width*0.25});
            QCOMPARE(Hovered,2);
            Move({Width*0.4,Width*0.25});
            QCOMPARE(Hovered,3);
            QCOMPARE(Clicked,0);
            QTest::mouseClick(&Canvas,Qt::LeftButton,{},QPoint(Width/2,Width/4));
            QCOMPARE(Clicked,3);
            Clicked=0;
            QEvent Leave(QEvent::Leave);
            QApplication::sendEvent(&Canvas,&Leave);
            QCOMPARE(Hovered,0);
            Move({10,10});
            Canvas.Reset();
            QCOMPARE(Hovered,0);
        }
    }
    void framing()
    {
        const QJsonObject Message{{"op","select"},{"text","변경 적용(&A)"},{"id",52}};
        const auto Data=Frame(Message);
        QVERIFY(Data.size()>4);
        QCOMPARE(QCborValue::fromCbor(Data.mid(4)).toJsonValue().toObject(),Message);
        QVERIFY(Frame({{"text",QString(1100000,'A')}}).isEmpty());
    }
    void textAndConflict()
    {
        QPushButton Button("이름 바꾸기(&S)");
        Changes Edits;
        QVERIFY(!Edits.Set(&Button,"text",Button.text(),"비공개",false));
        QVERIFY(Edits.Set(&Button,"text",Button.text(),"변경 적용(&A)",true));
        QCOMPARE(Button.text(),QString("변경 적용(&A)"));
        QVERIFY(Edits.Undo());
        QCOMPARE(Button.text(),QString("이름 바꾸기(&S)"));
        QVERIFY(Edits.Redo());
        Button.setText("외부 변경");
        QVERIFY(!Edits.Undo());
        QCOMPARE(Edits.Restore(),1);
        QCOMPARE(Button.text(),QString("외부 변경"));
        QAction Action("새로 고침");
        QVERIFY(Edits.Set(&Action,"text","새로 고침","다시 읽기",true));
        QVERIFY(Edits.Reset(&Action,"text"));
        QCOMPARE(Action.text(),QString("새로 고침"));
        QLineEdit Secret("private");
        Secret.setEchoMode(QLineEdit::Password);
        QVERIFY(Describe(&Secret,true).isEmpty());
    }
    void destroyed()
    {
        Changes Edits;
        auto* Label=new QLabel;
        Label->setTextFormat(Qt::PlainText);
        QVERIFY(Edits.Set(Label,"text","","테스트",true));
        delete Label;
        QCOMPARE(Edits.Restore(),0);
    }
    void propertyRefresh()
    {
        InspectorTable Tree({"속성","값","출처 / 형식"});
        Tree.setRootIsDecorated(true);
        Tree.resize(920,320);
        Tree.show();
        QJsonArray Values;
        for (int I=0;I<90;++I)
            Values.append(Field{"Grid · 모델",QString("index[%1].DisplayRole").arg(I),"CFSProxyModel · QString",I}.Describe());
        Tree.UpdateProperties(Values,{});
        QTRY_COMPARE(Tree.header()->length(),Tree.viewport()->width());
        auto* Heading=Tree.topLevelItem(0);
        Tree.setCurrentItem(Heading->child(1));
        Tree.scrollToItem(Heading->child(40),QAbstractItemView::PositionAtTop);
        QTest::qWait(100);
        const int Scroll=Tree.verticalScrollBar()->value();
        QVERIFY(Scroll>0);
        const int OldWidth=Tree.columnWidth(1);
        auto Row=Values.at(1).toObject();
        Row["value"]=QString(80,'W');
        Values[1]=Row;
        Tree.UpdateProperties(Values,{});
        QTRY_VERIFY(Tree.columnWidth(1)>OldWidth);
        QCOMPARE(Tree.verticalScrollBar()->value(),Scroll);
        QCOMPARE(Tree.currentItem()->text(1),Row["value"].toString());
        auto* First=Tree.itemAt(QPoint(1,0));
        QVERIFY(First);
        const auto Key=First->text(0);
        Values.prepend(Field{"Grid · 모델","extra","test",0}.Describe());
        Tree.UpdateProperties(Values,{});
        QTest::qWait(100);
        QCOMPARE(Tree.itemAt(QPoint(1,0))->text(0),Key);
        Tree.resize(560,300);
        QTRY_COMPARE(Tree.header()->length(),Tree.viewport()->width());
    }
    void modelValues()
    {
        struct ProxyModel : QSortFilterProxyModel {
            QVariant data(const QModelIndex& Index,int Role) const override
            {
                if (Role==Qt::DisplayRole) return QStringLiteral("표시 파일");
                return QSortFilterProxyModel::data(Index,Role);
            }
        } Proxy;
        QStandardItemModel Source(2,1);
        Source.setData(Source.index(1,0),"원본 파일");
        Proxy.setSourceModel(&Source);
        Proxy.setFilterFixedString("원본");
        QTableView View;
        View.setModel(&Proxy);
        View.setCurrentIndex(Proxy.index(0,0));
        auto* Adapter=new GridAdapter(&View);
        Adapter->snapshot_=[] {return QVariantMap{};};
        Adapter->alternating_=[] {return false;};
        Adapter->hit_=[&](QPoint){return View.currentIndex();};
        Adapter->Pick({});
        const auto Values=Describe(&View,true);
        for (const auto& Group:QStringList{"Model","Grid · 모델"}) {
            auto Get=[&](QString Key) {
                for (const auto& F:Values) if (F.group_==Group && F.name_==Key) return F.value_.toString();
                return QString();
            };
            QCOMPARE(Get("index[0]"),QString("0, 0"));
            QCOMPARE(Get("index[1]"),QString("1, 0"));
            QCOMPARE(Get("index[0].DisplayRole"),QString("표시 파일"));
            QCOMPARE(Get("index[1].DisplayRole"),QString("원본 파일"));
            QCOMPARE(Get("index[0].EditRole"),QString("원본 파일"));
        }
        for (const auto& F:Describe(&View,false)) QVERIFY(!F.value_.toString().contains("파일"));
    }
    void grid()
    {
        struct View {
            bool value_=false;
            View& options(){return *this;}
            int getRowCount(){return 10;}
            int getColumnCount(){return 4;}
            int focusedRowIndex(){return 2;}
            bool rowAutoHeight(){return false;}
            int gridLines(){return 0;}
            bool alternatingRowColors(){return value_;}
            void setAlternatingRowColors(bool Value){value_=Value;}
        } Model;
        QWidget Panel;
        auto* Grid=GridAdapter::Bind(&Panel,&Model,"GridBandedTableView",true);
        QStandardItemModel Rows(10,4);
        Grid->hit_=[&](QPoint){return Rows.index(5,0);};
        Grid->Pick({});
        Changes Edits;
        {
            QWidget Viewport(&Panel);
            QVERIFY(Edits.Set(&Viewport,"grid.enabled","false","true",false));
            QVERIFY(Edits.Set(&Viewport,"grid.row","-1","5",false));
            QVERIFY(!Grid->Matches(Rows.index(1,0)));
            QVERIFY(Grid->Matches(Rows.index(5,0)));
            QVERIFY(!Edits.Set(&Viewport,"grid.display","","sample",false));
            QVERIFY(Edits.Set(&Viewport,"grid.display","","sample",true));
            QVERIFY(Edits.Set(&Viewport,"grid.alternatingRowColors","false","true",false));
            QVERIFY(Model.value_);
            Rows.clear(); Rows.setColumnCount(4); Rows.setRowCount(10);
            QVERIFY(!Grid->Matches(Rows.index(5,0)));
            QVERIFY(!QJsonDocument(Edits.List(false)).toJson().contains("sample"));
        }
        QCOMPARE(Edits.Restore(),0);
        QVERIFY(!Model.value_);
        QVERIFY(!Grid->Matches(Rows.index(5,0)));
    }
#ifdef HC_INSPECTOR_TEST_GRID
    void qtitanPanel()
    {
        QStandardItemModel Model(30,3);
        Qtitan::Grid Panel;
        Panel.setViewType(Qtitan::Grid::BandedTableView);
        auto* View=Panel.view<Qtitan::GridBandedTableView>();
        View->options().setRowAutoHeight(false);
        View->options().setAutoCreateColumns(true);
        View->setModel(&Model);
        auto* Adapter=GridAdapter::Bind(&Panel,View,"GridBandedTableView",true);
        Panel.resize(600,400);
        Panel.show();
        QTRY_VERIFY(!Adapter->cells_(&Panel).isEmpty());
        const auto Cell=Adapter->cells_(&Panel).first();
        Adapter->Pick(Panel.mapToGlobal(Cell.first.center()),4);
        QCOMPARE(Adapter->picked_,Cell.second);
        Changes Edits;
        const auto Height=View->options().cellHeight();
        const auto New=Height==32?40:32;
        QVERIFY(Edits.Set(Panel.viewport(),"grid.view.rowHeight",QString::number(Height),QString::number(New),false));
        QCOMPARE(View->options().cellHeight(),New);
        QCOMPARE(Edits.Restore(),0);
        QCOMPARE(View->options().cellHeight(),Height);
        Model.clear();
        QVERIFY(!Adapter->picked_.isValid());
    }
#endif
    void dynamicProperties()
    {
        QPushButton B;
        Changes Edits;
        QVERIFY(!Edits.Dynamic(&B,"objectName","x",{}));
        QVERIFY(!Edits.Dynamic(&B,"hc.private",42,{}));
        B.setObjectName("sampleButton");
        QVERIFY(Edits.Dynamic(&B,"preview_count",42,{}));
        QVERIFY(!Edits.Dynamic(&B,"preview_count",3,{}));
        QVERIFY(Edits.Set(&B,"dynamic.preview_count","42","7",true));
        QVERIFY(Edits.Dynamic(&B,"preview_count",{},7));
        QVERIFY(!B.property("preview_count").isValid());
        QVERIFY(Edits.Undo());
        QCOMPARE(B.property("preview_count").toInt(),7);
        const auto Rows=Edits.List(true);
        QVERIFY(!QJsonDocument(Edits.List(false)).toJson().contains("dynamicBefore"));
        QCOMPARE(Edits.Restore(),0);
        QVERIFY(Edits.Replay(Rows,{&B}));
        QCOMPARE(B.property("preview_count").toInt(),7);
        QVERIFY(Edits.Undo());
        QVERIFY(!B.property("preview_count").isValid());
    }
    void introspection()
    {
        QPushButton Source;
        const auto Count=[&](){
            for (auto Entry:Methods(&Source)) {
                const auto Row=Entry.toArray();
                if (Row.at(1)=="clicked(bool)") return Row.at(2).toString().toInt();
            }
            return -1;
        };
        const int Before=Count();
        QVERIFY(Before>=0);
        const auto Connection=connect(&Source,&QPushButton::clicked,this,[]{});
        QCOMPARE(Count(),Before+1);
        disconnect(Connection);
        QCOMPARE(Count(),Before);
        QVERIFY(ResourcePage({{"path","C:/Windows"}}).isEmpty());
        QVERIFY(ResourcePage({{"path",":/../"}}).isEmpty());
        const auto Root=ResourcePage({{"path",":/"}});
        QVERIFY(Root.contains("resources"));
        QVERIFY(Root["resources"].toArray().size()<=256);
    }
    void macro()
    {
        QPushButton Button("old");
        Button.setObjectName("test");
        Changes Edits;
        QVERIFY(Edits.Set(&Button,"text","old","first",true));
        QVERIFY(Edits.Set(&Button,"text","first","second",true));
        auto Rows=Edits.List(true);
        QCOMPARE(Edits.Restore(),0);
        QVERIFY(Edits.Replay(Rows,{&Button}));
        QCOMPARE(Button.text(),QString("second"));
        QVERIFY(Edits.Undo());
        QCOMPARE(Button.text(),QString("old"));
        QVERIFY(Edits.Redo());
        QCOMPARE(Button.text(),QString("second"));
        QCOMPARE(Edits.Restore(),0);
        Rows.append(Rows.first());
        QVERIFY(!Edits.Replay(Rows,{&Button}));
        QCOMPARE(Button.text(),QString("old"));
    }
    void style()
    {
        QPushButton B;
        const auto Color=B.palette().color(QPalette::Active,QPalette::Button);
        const auto Mask=B.palette().resolveMask();
        Changes E;
        QVERIFY(!E.Set(&B,"styleSheet","","image:url(file)",true));
        QVERIFY(E.Set(&B,"palette.Button",Display(Color),"#ff123456",true));
        QVERIFY(E.Set(&B,"styleSheet","","color: red",true));
        QCOMPARE(E.Restore(),0);
        QVERIFY(B.styleSheet().isEmpty());
        QCOMPARE(B.palette().resolveMask(),Mask);
    }
    void drawing()
    {
        QWidget Owner;
        GridAdapter A(&Owner);
        QStandardItemModel Model(2,2);
        A.hit_=[&](QPoint){return Model.index(0,1);};
        A.Set("pickedOnly",true);
        A.Set("row",-1);A.Set("column",-1);
        A.Set("enabled",true);A.Set("showRects",true);
        A.Pick({},2);
        QVERIFY(A.Matches(Model.index(0,0)));
        QVERIFY(!A.Matches(Model.index(1,1)));
        A.Pick({},3);
        QVERIFY(A.Matches(Model.index(1,1)));
        QVERIFY(!A.Matches(Model.index(0,0)));
        QImage Img(120,30,QImage::Format_ARGB32);
        Img.fill(Qt::white);
        QPainter P(&Img);
        A.cells_=[&](QWidget*){
            return GridAdapter::Cells{{Img.rect(),QPersistentModelIndex(Model.index(0,1))}};
        };
        A.Pick(Owner.mapToGlobal(QPoint(10,10)),6);
        A.Measure(true);
        {
            GridAdapter::Sample T(&A,"test.paint");
            A.Read(Model.index(0,1),Qt::DisplayRole);
            A.Guides(&P,Img.rect(),{28,2,87,26},{4,6,16,16},Owner.font(),Qt::AlignCenter);
        }
        A.Measure(false);
        QCOMPARE(A.counters_.value("test.paint").calls_,1);
        QCOMPARE(A.counters_.value("model.data").calls_,1);
        QCOMPARE(A.last_.value("paintRegion").toString(),QString("Icon"));
        QVERIFY(A.last_.value("baseline").toInt()>0);
        QVERIFY(Img.pixelColor(0,0)!=QColor(Qt::white));
    }
    void inherited()
    {
        QWidget Parent;
        QPushButton Button(&Parent);
        Changes Edits;
        auto Font=Button.font();
        Font.setPixelSize(19);
        QVERIFY(Edits.Set(&Button,"font.preview",Button.font().toString(),Font.toString(),false));
        QCOMPARE(Button.font().pixelSize(),19);
        QCOMPARE(Edits.Restore(),0);
        QVERIFY(!Button.testAttribute(Qt::WA_SetFont));
    }
    void scintilla()
    {
        ScintillaEditBase Edit;
        QCOMPARE(Inspectable(Edit.viewport()),&Edit);
        Edit.send(SCI_SETCODEPAGE,SC_CP_UTF8);
        Edit.sends(SCI_SETTEXT,0,"한글\r\ntext");
        Edit.send(SCI_SETSEL,0,6);
        const auto Old=Edit.send(SCI_GETTABWIDTH);
        Edit.send(SCI_SETREADONLY,1);
        Changes Edits;
        QVERIFY(Edits.Set(&Edit,"tabWidth",QString::number(Old),"3",false));
        QCOMPARE(Edit.send(SCI_GETTABWIDTH),3);
        Edit.send(SCI_RESETELEMENTCOLOUR,SC_ELEMENT_CARET_LINE_BACK);
        QVERIFY(Edits.Set(&Edit,"currentLine","기본값","#44332211",false));
        QVERIFY(Edit.send(SCI_GETELEMENTISSET,SC_ELEMENT_CARET_LINE_BACK));
        QVERIFY(Edits.Reset(&Edit,"currentLine"));
        QVERIFY(!Edit.send(SCI_GETELEMENTISSET,SC_ELEMENT_CARET_LINE_BACK));
        QCOMPARE(Edits.Restore(),0);
        QCOMPARE(Edit.send(SCI_GETTABWIDTH),Old);
        QCOMPARE(Edit.send(SCI_GETSELECTIONEND),6);
        QCOMPARE(Edit.send(SCI_GETREADONLY),1);
        QVERIFY(!Edits.Set(&Edit,"readOnly","1","0",true));
    }
};

int main(int Argc,char** Argv)
{
    QApplication App(Argc,Argv);
    if (App.arguments().contains("--fixture")) {
        QDialog Dialog;
        Dialog.setWindowTitle("HyperInspector · 테스트");
        auto* Layout=new QVBoxLayout(&Dialog);
        auto* Button=new QPushButton("이름 바꾸기(&S)");
        Button->setObjectName("acceptButton");
        Layout->addWidget(Button);
        auto* Editor=new ScintillaEditBase;
        Editor->setObjectName("textEditor");
        Editor->sends(SCI_SETTEXT,0,"// 한글\r\nint main() {}");
        Layout->addWidget(Editor);
        Install(&App);
        Dialog.resize(640,420);
        Dialog.show();
        return App.exec();
    }
    InspectorTests Tests;
    return QTest::qExec(&Tests,Argc,Argv);
}

#include "tests.moc"
