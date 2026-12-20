#include "stdafx.h"
#include "runtime/binarySession.hpp"
/// 모듈
#include "widgets/hexCompareView.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QtWidgets>
#include <fmstyle/ThemeManager.h>
using namespace hc::compare;
class HexTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/malgun.ttf");
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/consola.ttf");
        qApp->setFont(QFont("Malgun Gothic",9));
    }
    void scale()
    {
        for(qint64 Total:{qint64(1),qint64(4096),qint64(1)<<33,std::numeric_limits<qint64>::max()}){
            QCOMPARE(HexScale(0,Total,4096),qint64(0));QCOMPARE(HexScale(Total,Total,4096),qint64(4096));
            if(Total>1){QVERIFY(HexScale(Total/2,Total,4096)>=2047);QVERIFY(HexScale(Total/2,Total,4096)<=2048);}
        }
        for(int I=0;I<1000;++I)QCOMPARE(HexScale(I,1000,4096),qint64(I)*4096/1000);
    }
    void fullIndex()
    {
        QByteArray A(20000,'a'),B=A;for(int I=0;I<20000;I+=2)B[I]='b';
        auto C=CompareBinary({BinaryFromBytes(A),BinaryFromBytes(B)},"none",{});
        QCOMPARE(C->changeCount_,qint64(10000));QCOMPARE(C->different_,qint64(10000));QCOMPARE(C->Change(9999).begin_[0],qint64(19998));
        QCOMPARE(C->At(19998).changed_,quint64(1));QCOMPARE(C->At(19999).changed_,quint64(0));
        QVERIFY(C->overview_[0][4094]!=0);QCOMPARE(C->Json()["ranges"].toArray().size(),4096);
    }
    void progressAndCancellation()
    {
        QTemporaryDir Dir; const auto Path = Dir.filePath("progress.bin");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(QByteArray(3 * 1024 * 1024, 'a')), qint64(3 * 1024 * 1024)); }
        Budget Limits; Limits.progress_ = std::make_shared<ComparisonProgress>();
        auto Document = OpenBinary(Path, Limits);
        auto Progress = Limits.progress_->Read();
        QCOMPARE(Progress.phase_, ComparisonProgress::Phase::Read);
        QCOMPARE(Progress.completed_, std::uint64_t(Document.size_)); QCOMPARE(Progress.total_, Progress.completed_);
        QVERIFY(BinaryProgressText(Progress).contains("100%"));
        const auto Different = BinaryFromBytes("different");
        const auto Comparison = CompareBinary({Document, Different}, "none", Limits);
        Progress = Limits.progress_->Read();
        QCOMPARE(Progress.phase_, ComparisonProgress::Phase::Index);
        QCOMPARE(Progress.completed_, std::uint64_t(Comparison->changeCount_)); QCOMPARE(Progress.total_, Progress.completed_);
        std::atomic_bool Canceled{true}; Limits.canceled_ = &Canceled;
        QVERIFY_EXCEPTION_THROWN(CompareBinary({Document, Different}, "none", Limits), Failure);
    }
    void alignment()
    {
        QByteArray A;for(int I=0;I<512;++I)A.append(char((I*37+I/7)%256));auto B=A;B.insert(64,"inserted!");
        for(auto Mode:{QString("none"),QString("fast"),QString("complete")}){
            auto C=CompareBinary({BinaryFromBytes(A),BinaryFromBytes(B)},Mode,{});qint64 Left=0,Right=0,Position=0;
            for(qint64 I=0;I<C->runCount_;++I){auto R=C->Run(I);QCOMPARE(R.begin_[0],Left);QCOMPARE(R.begin_[1],Right);QCOMPARE(R.position_,Position);
                if(!R.changed_)QCOMPARE(ReadBinary(C->documents_[0],Left,R.size_[0]),ReadBinary(C->documents_[1],Right,R.size_[1]));
                Left+=R.size_[0];Right+=R.size_[1];Position+=R.length_;}
            QCOMPARE(Left,qint64(A.size()));QCOMPARE(Right,qint64(B.size()));
            if(Mode!="none"){QCOMPARE(C->changeCount_,qint64(1));QCOMPARE(C->Change(0).size_[0],qint64(0));QCOMPARE(C->Change(0).size_[1],qint64(9));QCOMPARE(C->Position(0,64),qint64(73));}
        }
    }
    void streamedFilesKeepFinalIndex()
    {
        constexpr qsizetype BlockSize = 1024 * 1024;
        QTemporaryDir Dir;
        const std::array<QString, 2> Paths{Dir.filePath("left.bin"), Dir.filePath("right.bin")};
        QByteArray Left(2 * BlockSize + 129, 'a');
        Left.replace(BlockSize + 30, 16, "0123456789ABCDEF");
        auto Right = Left;
        Right.insert(BlockSize + 15, "inserted");
        Right.append("tail");
        for (int Side = 0; Side < 2; ++Side) {
            QFile File(Paths[Side]); QVERIFY(File.open(QIODevice::WriteOnly));
            const auto& Bytes = Side ? Right : Left;
            QCOMPARE(File.write(Bytes), qint64(Bytes.size()));
        }
        const std::array<BinaryDocument, 2> Documents{OpenBinary(Paths[0], {}), OpenBinary(Paths[1], {})};
        for (const auto& Mode : {QString("none"), QString("fast"), QString("complete")}) {
            BinaryProgressChannel Progress;
            const auto Expected = CompareBinary(Documents, Mode, {});
            const auto Final = CompareBinaryFiles(Paths, Mode, {}, Progress);
            const auto Preview = Progress.Take();
            QVERIFY(Preview && Preview->pending_ && !Final->pending_);
            QCOMPARE(Final->Json(), Expected->Json());
            QCOMPARE(Preview->runCount_, Final->runCount_);
            QCOMPARE(Preview->Change(Preview->changeCount_ - 1).position_, Final->Change(Final->changeCount_ - 1).position_);
            QCOMPARE(ReadBinary(Preview->documents_[1], Right.size() - 4, 4), QByteArray("tail"));
            QVERIFY(!Progress.Take());
        }
    }
    void editsAndSearch()
    {
        auto Original=BinaryFromBytes("abcdefgh"),Insert=BinaryFromBytes("XYZ");auto Changed=ReplaceBinary(Original,2,4,Insert,0,3);
        QCOMPARE(ReadBinary(Changed,0,100),QByteArray("abXYZefgh"));QCOMPARE(ReadBinary(Original,0,100),QByteArray("abcdefgh"));
        auto Deleted=ReplaceBinary(Changed,2,5,BinaryFromBytes({}),0,0);QCOMPARE(ReadBinary(Deleted,0,100),QByteArray("abefgh"));
        QByteArray Big(2*1024*1024,'x');Big.replace(1024*1024-2,6,"needle");auto Document=BinaryFromBytes(Big);
        QCOMPARE(FindBinary(Document,"needle",0,false,{}),qint64(1024*1024-2));QCOMPARE(FindBinary(Document,"needle",Big.size(),true,{}),qint64(1024*1024-2));
        QVERIFY_EXCEPTION_THROWN(ReplaceBinary(Original,-1,0,Insert,0,3),Failure);
    }
    void conversions()
    {
        QCOMPARE(ReadBinary(ConvertBinary(BinaryFromBytes("41 00 42\r\n"),"hex",{}),0,100),QByteArray("A\0B",3));
        QCOMPARE(ReadBinary(ConvertBinary(BinaryFromBytes("YQ==\r\n"),"base64",{}),0,100),QByteArray("a"));
        QCOMPARE(ReadBinary(ConvertBinary(BinaryFromBytes("YWJjZGU="),"base64",{}),0,100),QByteArray("abcde"));
        QVERIFY_EXCEPTION_THROWN(ConvertBinary(BinaryFromBytes("4Z"),"hex",{}),Failure);
        QVERIFY_EXCEPTION_THROWN(ConvertBinary(BinaryFromBytes("YQ==Z"),"base64",{}),Failure);
        QVERIFY_EXCEPTION_THROWN(ConvertBinary(BinaryFromBytes("4"),"hex",{}),Failure);
    }
    void shortAlignmentAndSourceLock()
    {
        auto C=CompareBinary({BinaryFromBytes("abc"),BinaryFromBytes("aXbc")},"complete",{});
        QCOMPARE(C->changeCount_,qint64(1));QCOMPARE(C->Change(0).size_[0],qint64(0));QCOMPARE(C->Change(0).size_[1],qint64(1));
        QTemporaryDir Dir;auto Path=Dir.filePath("lock.bin");{QFile F(Path);QVERIFY(F.open(QIODevice::WriteOnly));F.write("abc");}
        auto D=OpenBinary(Path,{});SetBinarySourceLock(D,0,{});{QFile F(Path);QVERIFY(!F.open(QIODevice::WriteOnly));}
        SetBinarySourceLock(D,-1,{});{QFile F(Path);QVERIFY(F.open(QIODevice::WriteOnly));F.write("new");}
    }
    void externalConversion()
    {
        const auto Config=QJsonObject{{"program",QCoreApplication::applicationFilePath()},{"arguments",QJsonArray{"--hex-converter","%s","%t"}}};
        BinaryDocument Converted;try{Converted=ConvertBinary(BinaryFromBytes("converter data"),"external:"+QString::fromUtf8(QJsonDocument(Config).toJson(QJsonDocument::Compact)),{});}catch(const std::exception& E){QFAIL(E.what());}
        QCOMPARE(ReadBinary(Converted,0,100),QByteArray("converter data"));
    }
    void emptyAndEof()
    {
        auto C=CompareBinary({BinaryFromBytes({}),BinaryFromBytes("a")},"complete",{});
        QCOMPARE(C->length_,qint64(1));QCOMPARE(C->Change(0).size_[0],qint64(0));QVERIFY(C->overview_[0][0]&8);
        C=CompareBinary({BinaryFromBytes({}),BinaryFromBytes({})},"none",{});QCOMPARE(C->runCount_,qint64(0));QCOMPARE(C->Position(0,0),qint64(0));
    }
    void highAddress()
    {
        auto Backing=std::make_shared<BinaryBacking>();const qint64 Size=(qint64(1)<<32)+17;
        QVERIFY(Backing->file_.resize(Size));QVERIFY(Backing->file_.seek(Size-1));QCOMPARE(Backing->file_.write("Z",1),qint64(1));QVERIFY(Backing->file_.flush());
        BinaryDocument D;D.size_=Size;D.pieces_.push_back({Backing,0,Size});QCOMPARE(ReadBinary(D,Size-1,1),QByteArray("Z"));
        BinaryComparison C;C.documents_={D,D};C.runs_=std::make_shared<BinaryBacking>();C.runCount_=1;C.length_=Size;
        HexRun R{{0,0},{Size,Size},0,Size,0};QCOMPARE(C.runs_->file_.write(reinterpret_cast<char*>(&R),sizeof(R)),qint64(sizeof(R)));QVERIFY(C.runs_->file_.flush());
        QCOMPARE(C.Position(1,Size-1),Size-1);QCOMPARE(C.At(Size-1).length_,Size);
    }
    void saveConflict()
    {
        QTemporaryDir Dir;QVERIFY(Dir.isValid());QString Path=Dir.filePath("test.bin");{QFile F(Path);QVERIFY(F.open(QIODevice::WriteOnly));F.write("original");}
        auto D=OpenBinary(Path,{});auto Changed=ReplaceBinary(D,0,D.size_,BinaryFromBytes("changed"),0,7);Request Input;
        auto Saved=SaveBinary(Input,Changed,Path,{true,D.original_.entry_.id_.revision_},{});QCOMPARE(ReadBinary(Saved,0,100),QByteArray("changed"));
        QVERIFY_EXCEPTION_THROWN(SaveBinary(Input,D,Path,{true,D.original_.entry_.id_.revision_},{}),Failure);
        QVERIFY_EXCEPTION_THROWN(SaveBinary(Input,D,Path,InspectBinaryTarget(Path,{}),{}),Failure);
        QFile F(Path);QVERIFY(F.open(QIODevice::ReadOnly));QCOMPARE(F.readAll(),QByteArray("changed"));
    }
    void canceled()
    {
        std::atomic_bool Canceled{true};Budget B;B.canceled_=&Canceled;
        QVERIFY_EXCEPTION_THROWN(CompareBinary({BinaryFromBytes("a"),BinaryFromBytes("b")},"none",B),Failure);
    }
    void view()
    {
        auto& Theme=fm::style::ThemeManager::instance();Theme.setDesign(fm::style::Design::Watercolor);Theme.install(*qobject_cast<QApplication*>(qApp));
        QByteArray A(4096,'A'),B=A;B.replace(128,8,"HEX TEST");B.append("END");auto C=CompareBinary({BinaryFromBytes(A),BinaryFromBytes(B)},"none",{});
        HexCompareView View({},C);View.resize(1500,800);View.show();QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(),10000);
        View.SetOverviewVisible(true);auto* Overview=View.findChild<QWidget*>("hexOverview");QVERIFY(Overview&&Overview->isVisible());QVERIFY(!View.Dirty());
        QTest::mouseClick(Overview,Qt::LeftButton,Qt::NoModifier,QPoint(20,100));QTRY_VERIFY(!View.Busy());QVERIFY(!View.Dirty());
        View.NavigateDifference(1);QTRY_VERIFY(!View.Busy());View.ShowFind();QVERIFY(View.findChild<QLineEdit*>("hexFind")->hasFocus());
        Overview->setFocus();View.SetOverviewVisible(false);QVERIFY(!Overview->isVisible());QVERIFY(View.findChild<QWidget*>("hexPane0")->hasFocus());
        auto* ReadOnly=View.findChild<QCheckBox*>("hexReadOnly");ReadOnly->setChecked(false);
        View.SetOverviewVisible(true);
        const auto OverviewBeforeEdit = Overview->grab().toImage();
        for(auto* A:View.findChildren<QAction*>())if(A->text()==QStringLiteral("복사 →")){A->trigger();break;}
        QVERIFY(View.Busy());
        QCOMPARE(Overview->grab().toImage(), OverviewBeforeEdit);
        QTRY_VERIFY(!View.Busy());QVERIFY(View.Dirty());QVERIFY(View.CanUndo(false));View.Undo(false);QTRY_VERIFY(!View.Busy());QVERIFY(!View.Dirty());View.Undo(true);QTRY_VERIFY(!View.Busy());QVERIFY(View.Dirty());View.Undo(false);QTRY_VERIFY(!View.Busy());
        auto* Pane=View.findChild<QWidget*>("hexPane0");Pane->setFocus();QTest::keyClick(Pane,Qt::Key_Home);QTRY_VERIFY(!View.Busy());QTest::keyClicks(Pane,"ff");QTRY_VERIFY(!View.Busy());QCOMPARE(ReadBinary(View.Comparison()->documents_[0],0,1),QByteArray(1,char(255)));View.Undo(false);QTRY_VERIFY(!View.Busy());QVERIFY(!View.Dirty());
        auto* Ascii=View.findChild<QCheckBox*>("hexAsciiInput"); QVERIFY(Ascii);
        Ascii->setFocus(); QTest::keyClick(Ascii, Qt::Key_Space);
        QVERIFY(Ascii->isChecked()); QTRY_VERIFY(Pane->hasFocus());
        QTest::keyClick(Pane, Qt::Key_Home); QTRY_VERIFY(!View.Busy());
        QTest::keyClicks(Pane,"Z"); QTRY_VERIFY(!View.Busy());
        QCOMPARE(ReadBinary(View.Comparison()->documents_[0],0,1),QByteArray("Z"));
        auto* List=View.findChild<QListWidget*>("hexDifferenceList");QVERIFY(List);QVERIFY(List->count()>0);
        const QString Capture=qEnvironmentVariable("HC_HEX_CAPTURE");if(!Capture.isEmpty()){QDir().mkpath(Capture);View.SetOverviewVisible(true);Theme.setScheme(fm::style::ThemeManager::Scheme::Light);QTest::qWait(100);View.grab().save(Capture+"/hex-product-light.png");Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);QTest::qWait(100);View.grab().save(Capture+"/hex-product-dark.png");}
    }
    void toolbarSpacing()
    {
        // Carbon 시안 cp-09-hex: 도구 줄 항목 사이 8, 묶음(차이 이동 | 복사 | 저장 · 취소 | 콤보 | 체크 상자) 사이 구분선,
        // 콤보 최소 폭 96 · 112 · 96 · 96. 스타일이 다시 적용되어도(테마 전환) 간격 8 을 유지한다.
        auto& Theme=fm::style::ThemeManager::instance();Theme.setDesign(fm::style::Design::PaperFluent);Theme.install(*qobject_cast<QApplication*>(qApp));
        auto C=CompareBinary({BinaryFromBytes("left"),BinaryFromBytes("right")},"none",{});
        HexCompareView View({},C);View.resize(1500,800);View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(),10000);
        auto* Bar=View.findChild<QToolBar*>("hexToolbar");QVERIFY(Bar);QCOMPARE(Bar->layout()->spacing(),8);
        int Separators=0;for(auto* A:Bar->actions())Separators+=A->isSeparator();QCOMPARE(Separators,4);
        const auto Gap=[](const QWidget* L,const QWidget* R){return R->geometry().left()-L->geometry().right()-1;};
        const auto Button=[Bar](const QString& Text)->QWidget*{for(auto* A:Bar->actions())if(A->text()==Text)return Bar->widgetForAction(A);return nullptr;};
        auto* Previous=Button(QStringLiteral("이전 차이"));auto* Next=Button(QStringLiteral("다음 차이"));auto* CopyLeft=Button(QStringLiteral("← 복사"));
        QVERIFY(Previous&&Next&&CopyLeft);QCOMPARE(Gap(Previous,Next),8);
        const int SeparatorExtent=Bar->style()->pixelMetric(QStyle::PM_ToolBarSeparatorExtent,nullptr,Bar);QCOMPARE(Gap(Next,CopyLeft),8+SeparatorExtent+8);
        const QList<QWidget*> Combos{View.findChild<QComboBox*>("hexAlignment"),View.findChild<QComboBox*>("hexWidth"),View.findChild<QComboBox*>("hexFilter"),View.findChild<QComboBox*>("hexLayout")};
        const int Minimum[]{96,112,96,96};
        for(int I=0;I<4;++I){QVERIFY(Combos[I]&&Combos[I]->isVisible());QVERIFY2(Combos[I]->width()>=Minimum[I],qPrintable(QString::number(Combos[I]->width())));if(I)QCOMPARE(Gap(Combos[I-1],Combos[I]),8);}
        auto Checks=Bar->findChildren<QCheckBox*>();QCOMPARE(Checks.size(),3);
        std::sort(Checks.begin(),Checks.end(),[](QWidget* L,QWidget* R){return L->x()<R->x();});
        QCOMPARE(Gap(Combos[3],Checks[0]),8+SeparatorExtent+8);QCOMPARE(Gap(Checks[0],Checks[1]),8);QCOMPARE(Gap(Checks[1],Checks[2]),8);
        // 테마 전환 · 스타일 다시 적용: QToolBarLayout 은 스타일 값을 다시 읽는다 — 막대 속성이 8 을 지킨다.
        QEvent Change(QEvent::StyleChange);QApplication::sendEvent(Bar,&Change);QCOMPARE(Bar->layout()->spacing(),8);
        Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);QTRY_COMPARE(Bar->layout()->spacing(),8);
        Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
    }
};
int main(int Argc,char** Argv)
{
    QApplication App(Argc,Argv);const auto Args=App.arguments();
    if(Args.size()==4&&Args[1]=="--hex-converter"){QFile Source(Args[2]),Target(Args[3]);if(!Source.open(QIODevice::ReadOnly)||!Target.open(QIODevice::WriteOnly|QIODevice::Truncate))return 1;auto Bytes=Source.readAll();return Target.write(Bytes)==Bytes.size()?0:1;}
    HexTests Tests;return QTest::qExec(&Tests,Argc,Argv);
}
#include "tstHex.moc"
