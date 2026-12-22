#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/countRequests.hpp"
#include "widgets/queryCompleter.hpp"
#include "widgets/queryEdit.hpp"
#include "widgets/resultView.hpp"
#include "widgets/searchStyle.hpp"

using namespace hc;
using namespace hc::search;
using State = IndexSession::State;

namespace
{
    void commit(SearchQueryEdit* Edit, QString Text)
    {
        Edit->selectAll();
        QInputMethodEvent Event;
        Event.setCommitString(Text);
        QApplication::sendEvent(Edit,&Event);
    }
}

void WindowTests::completionKeys()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,""});
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    auto* Popup = Window.findChild<QueryCompleter*>();
    auto* Table = Window.findChild<ResultView*>();
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    Edit->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(Edit->hasFocus(),600);
    QTest::keyClicks(Edit,"2026 e");
    QVERIFY(Popup->isVisible());
    QCOMPARE(Popup->Items().first().label_,"ext:");
    QTest::keyClick(Edit,Qt::Key_Up);
    QCOMPARE(Popup->Current(),Popup->Rows().size()-1);
    QTest::keyClick(Edit,Qt::Key_Down);
    QTest::keyClick(Edit,Qt::Key_Tab);
    QCOMPARE(Edit->text(),"2026 ext:");
    QVERIFY(Popup->isVisible());
    QCOMPARE(Popup->Items().first().label_,"ext:pdf");
    QTest::keyClick(Edit,Qt::Key_Return);
    QCOMPARE(Edit->text(),"2026 ext:pdf");
    QVERIFY(!Popup->isVisible());
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    QTest::keyClick(Edit,Qt::Key_Down);
    QVERIFY(Table->Current() >= 0);
    QTest::keyClick(Edit,Qt::Key_Space,Qt::ControlModifier);
    QTRY_VERIFY(Popup->isVisible());
    QTest::keyClick(Edit,Qt::Key_Escape);
    QVERIFY(!Popup->isVisible());
    QCOMPARE(Edit->text(),"2026 ext:pdf");
    QTest::keyClick(Edit,Qt::Key_Escape);
    QCOMPARE(Edit->text(),QString{});
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    commit(Edit,"2026 dc:");
    QVERIFY(Popup->isVisible());
    QVERIFY(Popup->Items().first().disabled_);
    QTest::keyClick(Edit,Qt::Key_Return);
    QTest::mouseClick(Popup,Qt::LeftButton,{},Popup->Rows().first().line_.center());
    QCOMPARE(Edit->text(),"2026 dc:");
    QCOMPARE(Window.Session()->Status(),State::Syntax);
    QTest::mouseClick(Edit,Qt::LeftButton);
    QVERIFY(!Popup->isVisible());
    commit(Edit,"2026 dm:t size:>10kb");
    Edit->setCursorPosition(9);
    QTest::keyClick(Edit,Qt::Key_Space,Qt::ControlModifier);
    QTRY_VERIFY(Popup->isVisible());
    QTest::mouseClick(Popup,Qt::LeftButton,{},Popup->Rows().first().line_.center());
    QCOMPARE(Edit->text(),"2026 dm:today size:>10kb");
    QCOMPARE(Edit->cursorPosition(),14);
    commit(Edit,"2026");
    QTest::keyClick(Edit,Qt::Key_Down,Qt::AltModifier);
    QTRY_VERIFY(Popup->isVisible());
    QCOMPARE(Edit->text(),"2026 ");
    QCOMPARE(Popup->Items().last().savedIndex_,2);
    QTest::mouseClick(Popup,Qt::LeftButton,{},Popup->Rows()[3].line_.center());
    QCOMPARE(Edit->text(),"ext:pdf;docx;xlsx;pptx dm:thisweek");
    Window.Present({Launch::Action::Show,""});
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    commit(Edit,"2026 e");
    QInputMethodEvent Pre("ㅅ",{});
    QApplication::sendEvent(Edit,&Pre);
    QVERIFY(!Popup->isVisible());
    QTest::keyClick(Edit,Qt::Key_Space,Qt::ControlModifier);
    QVERIFY(!Popup->isVisible());
    QInputMethodEvent End;
    QApplication::sendEvent(Edit,&End);
    commit(Edit,"ㅅㅇㄱㅎ");
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    QVERIFY(Popup->isVisible());
    const auto Jump = Popup->Items().at(1).jumpPath_;
    QTest::keyClick(Edit,Qt::Key_Down);
    QTest::keyClick(Edit,Qt::Key_Return);
    QCOMPARE(Edit->text(),"ㅅㅇㄱㅎ");
    QTRY_VERIFY(Table->Current() >= 0);
    QCOMPARE(Window.Session()->Cache().Rows().at(Table->Current()).path_,Jump);
    commit(Edit,"tag.p");
    QTest::keyClick(Edit,Qt::Key_Tab);
    QCOMPARE(Edit->text(),"tag.photo.camera:");
    QTRY_VERIFY(Popup->isVisible());
    QTest::keyClick(Edit,Qt::Key_Return);
    QCOMPARE(Edit->text(),"tag.photo.camera:\"Galaxy S26\" ");
    for (const auto& Screen : {QRect(-1920,-280,1920,1080),QRect(1440,320,1280,720),QRect(0,0,480,260)}) {
        const QRect Field(Screen.bottomRight()-QPoint(28,40),QSize(200,32));
        const auto Placed = QueryCompleter::Place(Screen,Field,{600,282},16);
        QVERIFY(Screen.contains(Placed));
        if (Screen.height() > 300) QCOMPARE(Placed.bottom(),Field.top()-3);
    }
}

void WindowTests::completionOptions()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services("ac-name");
    auto& Pages = Fixture.settings_.Draft().pages_;
    auto Pref = Pages["complete"].toObject();
    Pref["enabled"] = false;
    Pref["counts"] = false;
    Pref["shortcuts"] = false;
    Pref["limit"] = 4;
    Pages["complete"] = Pref;
    Fixture.settings_.Apply();
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,""});
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    auto* Popup = Window.findChild<QueryCompleter*>();
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    Edit->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(Edit->hasFocus(),600);
    commit(Edit,"2026 ext:");
    QVERIFY(!Popup->isVisible());
    QTest::keyClick(Edit,Qt::Key_Space,Qt::ControlModifier);
    QTRY_VERIFY(Popup->isVisible());
    QCOMPARE(Popup->Items().size(),4);
    QTest::qWait(160);
    QVERIFY(Popup->Rows().first().count_.isEmpty());
    QCOMPARE(Fixture.reads_->load(),1);
    commit(Edit,"ㅅㅇㄱㅎ");
    QTest::keyClick(Edit,Qt::Key_Space,Qt::ControlModifier);
    QTest::qWait(250);
    QVERIFY(!Popup->isVisible());
}

void WindowTests::completionCounts()
{
    struct Probe {
        std::atomic_int opens_{}, requests_{}, cancelled_{}, errors_{};
        std::atomic<qint64> first_{-1};
        QElapsedTimer clock_;
    };
    auto P = std::make_shared<Probe>();
    CountRequests Counts([P] {
        ++P->opens_;
        return [P](Operation Action,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
            if (++P->requests_ == 1) P->first_ = P->clock_.elapsed();
            if (Action != Operation::Read || Input.hide_ || Input.limit_ != 1 || Ticket.limit_ != 1
                || Ticket.offset_ || Input.scope_ != "D:/") ++P->errors_;
            if (Ticket.generation_ == 10 || Ticket.generation_ == 12) QThread::msleep(350);
            if (Stop.stop_requested()) ++P->cancelled_;
            IndexReply Reply;
            Reply.page_ = index::SearchPage{Ticket.generation_,{},1};
            return Reply;
        };
    });
    auto Input = Example("2026 ext:");
    Input.scope_ = "D:/";
    auto Plan = Suggest(Input).counts_;
    QSignalSpy Spy(&Counts,&CountRequests::counted);
    Plan.generation_ = 10;
    P->clock_.start();
    Counts.Start(Plan,{});
    QTest::qWait(60);
    QCOMPARE(P->requests_.load(),0);
    QVERIFY(Spy.empty());
    QTRY_COMPARE(P->requests_.load(),1);
    QVERIFY(P->first_.load() >= 100);
    Plan.generation_ = 11;
    Counts.Start(Plan,{});
    QTRY_COMPARE(Spy.size(),7);
    QTRY_COMPARE(P->cancelled_.load(),1);
    QCOMPARE(P->opens_.load(),8);
    QCOMPARE(P->requests_.load(),8);
    QCOMPARE(P->errors_.load(),0);
    for (const auto& Reply : Spy) {
        QCOMPARE(Reply[0].toUInt(),11u);
        QCOMPARE(Reply[2].toString(),"11개");
    }
    Plan.generation_ = 12;
    Counts.Start(Plan,{});
    QTRY_COMPARE(P->requests_.load(),9);
    Counts.Cancel();
    QTRY_COMPARE(P->cancelled_.load(),2);
    QCOMPARE(Spy.size(),7);
    Spy.clear();
    Input.hideInaccessible_ = true;
    Counts.Start(Suggest(Input).counts_,{},Input.rows_,false);
    QTRY_COMPARE(Spy.size(),7);
    QCOMPARE(Spy.first()[2].toString(),"6+개");
    QCOMPARE(P->requests_.load(),9);
    qInfo() << "before 100ms: 0, first ms" << P->first_.load() << "generations 10/11/12: 1/7/1, cancelled"
        << P->cancelled_.load() << "visible: 0 requests" << Spy.first()[2];
}

void WindowTests::completions_data()
{
    QTest::addColumn<QString>("id");
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("n");
    const auto Add = [](const char* Id, QString Source, int N) { QTest::newRow(Id) << QString(Id) << Source << N; };
    Add("ac-name","2026 e",6);
    Add("ac-ext","2026 ext:",7);
    Add("ac-ext-multi","2026 ext:pdf;",7);
    Add("ac-dm","2026 dm:",7);
    Add("ac-path","2026 path:D:\\Pro",7);
    Add("ac-recent","2026 ",6);
    Add("ac-chosung","ㅅㅇㄱㅎ",3);
    Add("ac-invalid","2026 dc:",1);
    Add("ac-tag-prefix","tag.p",1);
    Add("ac-tag-id","tag.photo.camera:",2);
    Add("ac-tag-artist","artist:",2);
    Add("ac-dark","2026 e",6);
}

void WindowTests::completions()
{
    QFETCH(QString,id);
    QFETCH(QString,source);
    QFETCH(int,n);
    verifyCompletion(id,source,n);
}

void WindowTests::verifyCompletion(const QString& id, const QString& source, int n, const QString& Pipe, const QString& Base)
{
    const bool Dark = id.endsWith("-dark");
    const bool Tags = id.startsWith("ac-tag-");
    const bool Compare = !Dark || !Pipe.isEmpty();
    const auto Root = qEnvironmentVariable("HC_SRH_CAPTURE");
    const auto File = qEnvironmentVariable("HC_SRH_DESIGN") + "/states/" + id;
    WindowFixture Fixture;
    auto Services = Fixture.Services(Dark ? "main-dark" : id);
    if (!Pipe.isEmpty()) {
        Services.fields_.clear();
        Services.open_ = [Native = NativeIndex(Pipe), Sample = Services.open_, Base] {
            return [Read = Native(), Layout = Sample(), Base](Operation Action, const SearchInput& Input,
                ResultCache::Ticket Ticket, std::stop_token Stop) {
                // 빈 검색 화면은 시안의 43행이다. 태그 제안과 실행은 파일을 심은 실제 임시 색인에서 얻는다.
                if (Action != Operation::Values && !Input.query_.Media()) return Layout(Action,Input,Ticket,Stop);
                auto Reply = Read(Action,Input,Ticket,Stop);
                if (Reply.page_) for (auto& Row : Reply.page_->rows_) {
                    if (Row.path_.isEmpty()) continue;
                    Row.path_ = Row.path_.mid(Base.size()+1);
                    Row.path_.insert(1,':');
                }
                if (Reply.stats_.contains("volumes"))
                    Reply.stats_["volumes"] = Layout(Operation::Stats,Input,{},Stop).stats_["volumes"];
                return Reply;
            };
        };
    }
    SearchWindow Window(Services);
    Window.resize(1440,900);
    Window.move(Window.screen()->availableGeometry().topLeft());
    Window.Present({Launch::Action::Show,""});
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    auto* Popup = Window.findChild<QueryCompleter*>();
    Edit->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(Edit->hasFocus(),600);
    if (id == "ac-invalid") {
        commit(Edit,"2026");
        QTRY_COMPARE(Window.Session()->Status(),State::Results);
    }
    Edit->setFocus();
    commit(Edit,source);
    QTRY_VERIFY(Popup->isVisible());
    QVERIFY(Edit->hasFocus());
    if (n == 7) {
        QVERIFY(Popup->Rows().first().count_.isEmpty());
        QTRY_VERIFY(!Popup->Rows().last().count_.isEmpty());
    }
    if (Tags && n == 2) {
        QTRY_COMPARE(Popup->Rows().size(),2);
        QTRY_COMPARE(Popup->Rows().last().count_,source == "artist:" ? "1개" : "2개");
    }
    QTRY_COMPARE(Window.Session()->Status(),id == "ac-invalid" ? State::Syntax : State::Results);
    QTest::qWait(80);
    QVERIFY2(Popup->isVisible() && Edit->hasFocus(),qPrintable(QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "none"));
    QCOMPARE(Popup->Items().size(),n);
    if (n == 7) QCOMPARE(Fixture.reads_->load(),9); // 첫 검색·입력 및 서로 다른 후보 일곱 개. 필터 변경은 로컬이다.
    const auto Origin = Popup->mapToGlobal(QPoint{}) - Window.mapToGlobal(QPoint{});
    const auto Image = Popup->grab().toImage();
    const auto Dpr = Image.devicePixelRatio();
    const auto& C = themeColorsFor(&Window);
    const auto Sample = [&](int X, int Y) { return Image.pixelColor(qRound(X*Dpr),qRound(Y*Dpr)); };
    const auto Ink = [&](QRect R, QColor Color) {
        int Best = 765;
        for (int Y = qRound(R.top()*Dpr); Y < qRound((R.bottom()+1)*Dpr); ++Y)
            for (int X = qRound(R.left()*Dpr); X < qRound((R.right()+1)*Dpr); ++X) {
                const auto Pixel = Image.pixelColor(X,Y);
                Best = std::min(Best,std::abs(Pixel.red()-Color.red())+std::abs(Pixel.green()-Color.green())
                    + std::abs(Pixel.blue()-Color.blue()));
            }
        return Best;
    };
    QCOMPARE(Origin,QPoint(source.startsWith("2026 ") ? 24 : 8,114));
    QCOMPARE(Popup->width(),600);
    QCOMPARE(Sample(10,10),C[T::Surface]);
    QCOMPARE(Sample(10,31),C[T::AccentSoft]);
    QCOMPARE(Sample(10,Popup->height()-10),C[T::Alt]);
    QCOMPARE(C.isDark(),Dark);
    QJsonArray Checks;
    QHash<QString,QList<QRect>> Design;
    QStringList Numbers, Labels, Highlights;
    if (!Root.isEmpty() && Compare) {
        QFile Json(File+".json");
        QVERIFY(Json.open(QIODevice::ReadOnly));
        for (const auto V : QJsonDocument::fromJson(Json.readAll()).object()["items"].toArray()) {
            const auto A = V.toObject();
            const auto Path = A["path"].toString();
            if (!Path.contains("div.pop.acp")) continue;
            const auto Tag = Path.section(" > ",-1);
            const auto Text = A["text"].toString();
            Design[Tag.startsWith("button.aci") ? "button.aci" : Tag.startsWith("span.fi.") ? "icon" : Tag]
                << QRect(A["x"].toInt(),A["y"].toInt(),A["w"].toInt(),A["h"].toInt());
            if (Tag.startsWith("button.aci")) { Labels.append(""); Highlights.append(""); }
            if (Path.contains("span.ell > ") && !Text.isEmpty()) Labels.last() += QString(Text).remove(' ');
            if (Path.contains("b.tk > ")) Highlights.last() += Text;
            if (Path.contains("span.num.") && !Text.isEmpty()) Numbers << Text;
        }
    }
    QStringList Errors;
    const auto Check = [&](QString Key, QRect R, bool Text = false) {
        auto Expected = R.translated(Origin);
        if (!Root.isEmpty() && Compare) {
            if (Design[Key].isEmpty()) { Errors << "missing "+Key; return; }
            Expected = Design[Key].takeFirst();
        }
        R.translate(Origin);
        const auto Rect = [](QRect A) { return QJsonArray{A.x(),A.y(),A.width(),A.height()}; };
        Checks.append(QJsonObject{{"name",Key},{"actual",Rect(R)},{"design",Rect(Expected)}});
        if (std::abs(R.x()-Expected.x()) > 1 || std::abs(R.y()-Expected.y()) > 1 ||
            std::abs(R.height()-Expected.height()) > 1 || (!Text && std::abs(R.width()-Expected.width()) > 1))
            Errors << Key;
    };
    Check("div.pop.acp",Popup->rect());
    QStringList Actual;
    int Bottom = 5;
    for (int I = 0; I < n; ++I) {
        const auto& Row = Popup->Rows()[I];
        const auto& Item = Popup->Items()[I];
        if (!Row.heading_.isEmpty()) {
            Check("div.acg",Row.heading_);
            QCOMPARE(Row.heading_.height(),24);
            Bottom += 24;
        }
        Check("button.aci",Row.line_);
        Check("span.akd",Row.badge_);
        if (!Row.icon_.isEmpty()) {
            Check("icon",Row.icon_);
            QCOMPARE(Row.icon_.size(),QSize(16,16));
            QVERIFY(!Row.image_.isNull());
        }
        Check("span.ell",Row.label_,true);
        QCOMPARE(Row.badge_.size(),QSize(40,18));
        QCOMPARE(Row.line_,QRect(1,Bottom,598,32));
        Bottom += 32;
        const auto Match = Item.label_.mid(Item.highlight_.start_,Item.highlight_.length_);
        const int Distance = Ink(Match.isEmpty() ? Row.label_.adjusted(0,0,-255,0) : Row.highlight_,
            C[Item.disabled_ ? T::Fg3 : Match.isEmpty() ? T::Fg : T::AccentFg]);
        Checks.append(QJsonObject{{"text",Item.label_},{"highlight",Match},{"inkDistance",Distance},
            {"count",Row.count_},{"disabled",Item.disabled_}});
        if (Distance > 40) Errors << "ink "+Item.label_+" "+QString::number(Distance);
        if (!Labels.empty()) {
            // DOM 추출기가 강조 조각 양끝의 공백을 잘라내므로 조각 결합 뒤 공백을 제외한다.
            const auto Label = QString(Item.label_).remove(' ');
            const int J = Item.jumpPath_.isEmpty() ? I : int(Labels.indexOf(Label));
            if (Labels.value(J) != Label || Highlights.value(J) != Match)
                Errors << Labels.value(I)+" / "+Item.label_+" / "+Match;
        }
        if (!Row.count_.isEmpty()) Actual << Row.count_;
    }
    Check("div.acf",QRect(1,Bottom+4,598,24));
    QCOMPARE(Popup->height(),Bottom+29);
    if (id == "ac-dm" && !Numbers.isEmpty()) {
        // S2 규칙대로 목업의 고정 기준일 대신 색인기의 현지 달력을 검증한다.
        const auto Data = Example(source);
        const auto Plan = Suggest(Data).counts_;
        for (int I = 0; I < n; ++I) {
            const index::SearchExpression Test(Plan.candidates_[I].query_.expression_,true);
            const index::SearchExpression Year("dm:thisyear",true);
            const auto Count = std::count_if(Data.rows_.cbegin(),Data.rows_.cend(),[&](const auto& R) {
                return Year.Matches(FileName(R.path_),R) && Test.Matches(FileName(R.path_),R);
            });
            Numbers[I] = Plan.Display(Count,true);
        }
    }
    if (!Root.isEmpty() && Compare && Actual != Numbers) Errors << "counts "+Actual.join(",")+" / "+Numbers.join(",");
    qInfo() << id << Dpr << Origin << Popup->size() << Actual;
    if (!Root.isEmpty()) {
        auto Shot = Window.grab().toImage();
        QPainter Paint(&Shot);
        Paint.drawImage(Origin,Image);
        Paint.end();
        const auto Save = [&](QString Name,const QImage& Product) {
            const auto Path = Root+"/"+Name+".png";
            if (!Compare) { QVERIFY(Product.save(Path)); return; }
            const QImage Reference(qEnvironmentVariable("HC_SRH_DESIGN")+"/states/"+Name+".png");
            QCOMPARE(Reference.size(),QSize(1440,900));
            QCOMPARE(Product.size(),QSize(qRound(1440*Dpr),qRound(900*Dpr)));
            QImage Pair(2880,900,QImage::Format_RGB32);
            QPainter P(&Pair);
            P.drawImage(0,0,Reference);
            P.drawImage(1440,0,Product);
            P.end();
            QVERIFY(Pair.save(Path));
            if (Dpr > 1) QVERIFY(Product.save(Root+"/"+Name+"-native.png"));
            if (Name == id) {
                QCOMPARE(Reference.pixelColor(Origin+QPoint(10,31)),C[T::AccentSoft]);
                QCOMPARE(Reference.pixelColor(Origin+QPoint(10,10)),C[T::Surface]);
                QCOMPARE(Reference.pixelColor(Origin+QPoint(10,Popup->height()-10)),C[T::Alt]);
            }
        };
        Shot.setDevicePixelRatio(Dpr);
        Save(id,Shot);
        if (!Pipe.isEmpty() && source == "artist:") {
            QTest::keyClick(Edit,Qt::Key_Down);
            QTest::keyClick(Edit,Qt::Key_Return);
            QCOMPARE(Edit->text(),R"(artist:"현장 팀" )");
            QCOMPARE(Window.windowTitle(),"‘artist:\"현장 팀\"’ — HyperSearch — HC 파일 검색");
            QTRY_COMPARE(Window.Session()->Status(),State::Results);
            QCOMPARE(Window.Session()->Cache().Total(),1u);
            QCOMPARE(FileName(Window.Session()->Cache().Rows().first().path_),"현장 녹음.flac");
            Window.findChild<ResultView*>()->setFocus();
            QTest::qWait(300);
            auto* Empty = Window.findChild<QLabel*>("pvEmpty");
            QVERIFY(Empty->isVisible());
            QVERIFY(!Window.findChild<QWidget*>("pvLabel0")->isVisible());
            QVERIFY(qAbs(Empty->mapTo(&Window,Empty->rect().center()).y()-514) <= 1);
            Save(Dark ? "tag-result-dark" : "tag-result",Window.grab().toImage());
        }
        QFile Out(Root+"/"+id+".json");
        QVERIFY(Out.open(QIODevice::WriteOnly));
        Out.write(QJsonDocument(Checks).toJson());
    }
    QVERIFY2(Errors.empty(),qPrintable(Errors.join(", ")));
}
