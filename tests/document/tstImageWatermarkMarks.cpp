#include "stdafx.h"
#include "UniqueLibs/document/imageWatermarkMarks.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일
#include "UniqueLibs/document/imageWatermarkKernels.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QColorSpace>
#include <QPainter>
#include <QTest>
#include <thread>

using namespace hc::document::watermark;

namespace
{
    enum Shape { Badge, Disk, Letters, Outline, Shadow, Scan, Strip };
    QImage Stamp(int Style)
    {
        QImage Ink(174,78,QImage::Format_RGBA8888);
        Ink.fill(0);
        QPainter Pen(&Ink);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.setPen(Qt::NoPen);
        if (Style == Badge || Style == Disk) {
            Pen.setBrush(QColor(147,147,147, Style == Badge ? 32 : 95));
            Pen.drawEllipse(QRect(42,3,90,72));
        }
        if (Style == Strip) {
            Pen.setBrush(QColor(110,115,120,70));
            Pen.drawRect(4,10,166,55);
        }
        // 설치한 글꼴이나 화면 배율에 따라 획이 달라지지 않도록 직접 그린다.
        for (int I = 0; I < 8; ++I) {
            const int X = 12+I*19;
            QPolygon Line{{X,48},{X+6,25+I%3},{X+13,49},{X+5,41}};
            if (Style == Outline || Style == Shadow) {
                Pen.setPen(QPen(Style == Outline ? QColor(Qt::white) : QColor(0,0,0,42),9));
                Pen.drawPolyline(Style == Outline ? Line : Line.translated(5,5));
            }
            const int Alpha[] = {60,136,85,255,232,215,170};
            Pen.setPen(QPen(Style == Shadow ? QColor(210,22,14,Alpha[Style]) : QColor(32,32,32,Alpha[Style]),
                Style == Letters ? 2 : 4));
            if (I%3 == 1) Pen.drawEllipse(QRect(X,25,14,24));
            else if (I%3 == 2) {
                Pen.drawArc(QRect(X,25,14,24),40*16,270*16);
                Pen.drawLine(X+2,37,X+12,37);
            } else Pen.drawPolyline(Line);
        }
        Pen.end();
        return Ink;
    }

    QImage Page(int I, int Style, bool Jpeg = false)
    {
        QImage Image(480,640,QImage::Format_ARGB32);
        Image.fill((I == 0 || I == 7) ? Qt::black : Qt::white);
        QPainter Painter(&Image);
        Painter.setPen(QPen(Qt::gray,3));
        Painter.drawRect(10,72,460,504);
        Painter.drawLine(20,90+I*19,451,92+I*8);
        const auto At = QPoint(152,Style == Scan || Style == Strip ? 0 : 278);
        if (Style >= 0) Painter.drawImage(At, Stamp(Style));
        Painter.end();
        if (!Jpeg) return Image;
        QByteArray Data;
        QBuffer Buffer(&Data);
        Buffer.open(QIODevice::WriteOnly);
        Image.save(&Buffer,"JPEG",85);
        return QImage::fromData(Data);
    }

    QList<MarkSample> Samples(int Style, bool Jpeg = false)
    {
        QList<MarkSample> Result;
        for (int I = 0; I < 12; ++I) {
            const auto Image = Page(I,Style,Jpeg);
            Result.append({I,Image,Image.size()});
        }
        return Result;
    }

    // 알맹이만 아는 원형이다. 왼쪽 끝을 상자에 붙여 상자 밖으로 나가는
    // 테두리까지 장 좌표로 올바르게 돌려주는지 확인한다.
    Mark Logo(bool TwoWords = false)
    {
        Mark M;
        M.page_ = {850,1100};
        M.id_ = QStringLiteral("logo");
        M.center_ = {400,440};
        M.samples_ = M.pages_ = 16;
        M.kind_ = Mark::Kind::Opaque;
        M.pattern_ = QImage(300,60,QImage::Format_RGBA8888);
        M.pattern_.fill(0);
        QPainter P(&M.pattern_);
        for (int I = 0; I < 8; ++I) {
            if (TwoWords && (I == 3 || I == 4)) continue;
            const int X = 38*I;
            P.fillRect(X,7,9,46,Qt::black);
            P.fillRect(X,7,25,9,Qt::black);
            P.fillRect(X,26,20,8,Qt::black);
            if (I%2) P.fillRect(X,44,25,9,Qt::black);
        }
        P.end();
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8);
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_ = M.mask_;
        return M;
    }

    QImage LogoPage(int Style,bool TwoWords = false)
    {
        const auto M = Logo(TwoWords);
        QImage Page(M.page_,QImage::Format_RGB32);
        Page.fill(Style == 0 ? Qt::white : Qt::black);
        QPainter P(&Page);
        if (Style == 3) P.fillRect(400,0,450,1100,Qt::white);
        if (Style == 2) {
            for (int X = 0; X < Page.width(); X += 16)
                P.fillRect(X,0,16,1100,X%32 ? QColor(90,90,90) : QColor(50,50,50));
        } else {
            // 알맹이를 칠하기 전 반경 4의 흰 붓을 지나가게 한다.
            for (int Y = 0; Y < M.mask_.height(); ++Y)
                for (int X = 0; X < M.mask_.width(); ++X) {
                    if (!M.mask_.constScanLine(Y)[X]) continue;
                    for (int D = -4; D <= 4; ++D) {
                        const int Half = int(std::sqrt(16-D*D));
                        P.fillRect(250+X-Half,410+Y+D,2*Half+1,1,Qt::white);
                    }
                }
        }
        P.drawImage(250,410,M.pattern_);
        P.end();
        return Page;
    }

    bool InHole(const MarkRepair& R,QPoint P)
    {
        for (const auto& Hole : R.holes_) {
            if (!Hole.area_.contains(P)) continue;
            const QPoint Local = P-Hole.area_.topLeft();
            if (Hole.mask_.constScanLine(Local.y())[Local.x()]) return true;
        }
        return false;
    }

    Mark Model(int Style)
    {
        Mark M;
        M.id_ = QString::number(Style);
        M.page_ = {480,640};
        M.center_ = {239,317};
        M.pattern_ = Stamp(Style);
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_ = M.mask_;
        M.kind_ = Style == Outline ? Mark::Kind::Opaque : Mark::Kind::Translucent;
        return M;
    }
}

class ImageWatermarkMarksTest : public QObject
{
    Q_OBJECT
private slots:
    void learn_data()
    {
        QTest::addColumn<int>("style");
        for (int I = Badge; I <= Strip; ++I) QTest::newRow(QByteArray::number(I)) << I;
    }
    void learn()
    {
        QFETCH(int, style);
        const auto Book = Samples(style,style == Badge || style == Shadow);
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        QVERIFY(!Marks.first().printed_);
        QVERIFY(Marks.first().pages_ >= 4);
        QVERIFY(!Marks.first().solid_);
        const auto Result = RepairMarks(Book[1].image_,{},Marks,{});
        QVERIFY(!Result.image_.isNull() || !Result.holes_.isEmpty());
        const auto Blank = RepairMarks(Page(1,-1),{},Marks,{});
        QVERIFY(Blank.image_.isNull() && Blank.holes_.isEmpty());
    }
    void displaced()
    {
        auto Book = Samples(Outline);
        // 스캔할 때 장마다 흔들린 머리글은 본문으로 간주한다.
        for (auto& S : Book) {
            S.image_ = Page(S.page_,-1);
            QPainter Painter(&S.image_);
            Painter.drawImage(152+S.page_%3,278+S.page_%2,Stamp(Outline));
        }
        for (const auto& M : LearnMarks(Book,{},{})) QVERIFY(M.printed_);
    }
    void mixed()
    {
        auto Book = Samples(Disk);
        Book[3].image_ = Page(3,-1);
        Book[8].image_ = Page(8,-1);
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        // 흰 바탕에서 윤곽이 일치하는 여덟 장만 학습에 넣는다.
        QCOMPARE(Marks.first().pages_,8);
        for (int I : {3,8}) {
            const auto R = RepairMarks(Book[I].image_,{},Marks,{});
            QVERIFY(R.image_.isNull() && R.holes_.isEmpty());
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Absent);
        }
        const auto Again = LearnMarks(Book,{},{});
        QCOMPARE(Marks.first().Encode(),Again.first().Encode());
        const auto Found = RecognizeMarks(Book[1],Marks,{});
        QVERIFY(!Found.isEmpty());
        QCOMPARE(Found.first().id_,Marks.first().id_);
        QVERIFY(RecognizeMarks(Book[3],Marks,{}).isEmpty());
        QCOMPARE(LearnMarks(Book,Marks,{}).first().id_,Marks.first().id_);
    }
    void printed()
    {
        auto Book = Samples(-1);
        for (auto& S : Book) {
            QPainter P(&S.image_);
            P.drawImage(QPoint(S.page_%2 ? 0 : 300,0),Stamp(Scan));
            P.setPen(QPen(Qt::gray,2));
            P.drawRect(225,600,10+S.page_,17);
        }
        const auto Marks = LearnMarks(Book,{},{});
        for (const auto& M : Marks) QVERIFY(M.printed_);
        QVERIFY(LearnMarks(Samples(-1),{},{}).isEmpty());
    }
    void scaled()
    {
        auto Book = Samples(Disk);
        for (auto& S : Book) {
            S.original_ = S.image_.size()*(.85+.05*(S.page_%5));
            S.image_ = S.image_.scaled(S.original_,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
        }
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        const auto Reduced = Book[3].image_.scaledToWidth(240,Qt::SmoothTransformation);
        const auto Result = RepairMarks(Reduced,Book[3].original_,Marks,{});
        QVERIFY(!Result.image_.isNull());
        QCOMPARE(Result.image_.size(),Reduced.size());
    }
    void variants()
    {
        auto Book = Samples(Outline);
        for (int I = 6; I < Book.size(); ++I) Book[I].image_ = Page(I,Letters);
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(Marks.size() >= 2);
        QVERIFY(Marks[0].id_ != Marks[1].id_);
        for (const auto& S : Book) {
            const auto R = RepairMarks(S.image_,{},Marks,{});
            // 가는 글자 판의 학습 표본은 모두 흰 종이다. 이 경우 최소 불투명도
            // 추정만으로는 먹 위에 생길 획을 구별할 수 없다. A와 색이 알려진
            // 같은 글자는 darkBackground에서 검은 장도 고치는지 따로 확인한다.
            if (S.page_ == 7) {
                QVERIFY(R.image_.isNull() && R.holes_.isEmpty());
                for (const auto& Item : R.items_) QCOMPARE(Item.state_,MarkRepair::State::Absent);
                continue;
            }
            QCOMPARE(std::count_if(R.items_.cbegin(),R.items_.cend(),[](const auto& Item) {
                return Item.state_ != MarkRepair::State::Absent;
            }),1);
        }
    }
    void darkBackground()
    {
        for (int Style : {Disk,Letters}) {
            const auto M = Model(Style);
            const auto Dark = Page(0,Style);
            const auto Known = RecognizeMarks({0,Dark,Dark.size()},{M},{});
            QCOMPARE(Known.size(),1);
            const auto R = RepairMarks(Dark,{},{M},{});
            QVERIFY(!R.image_.isNull());
            const auto Clean = Page(0,-1);
            QVERIFY(RecognizeMarks({0,Clean,Clean.size()},{M},{}).isEmpty());
            const auto Blank = RepairMarks(Clean,{},{M},{});
            QVERIFY(Blank.image_.isNull() && Blank.holes_.isEmpty());
        }
    }
    void strength_data()
    {
        QTest::addColumn<int>("style");
        QTest::addColumn<int>("scene");
        const char* Styles[] = {"badge","disk","","outline"};
        const char* Scenes[] = {"paper","gray","dots","stripes","dark"};
        for (int Style : {int(Badge),int(Disk),int(Outline)})
            for (int Scene = 0; Scene < 5; ++Scene)
                QTest::addRow("%s-%s",Styles[Style],Scenes[Scene]) << Style << Scene;
    }
    void strength()
    {
        // 여백과 그림에 걸쳐도 같은 책의 판은 배운 세기 그대로 쓰고, 옅게 찍은 다른 판만 다시 잰다.
        QFETCH(int,style);
        QFETCH(int,scene);
        const auto M = Model(style);
        for (double Opacity : {1.,.7}) {
            QImage Image(480,640,QImage::Format_ARGB32);
            Image.fill(Qt::white);
            QPainter P(&Image);
            if (scene == 1 || scene == 4) P.fillRect(scene == 1 ? 230 : 250,200,250,240,scene == 1 ? QColor(205,205,205) : QColor(120,120,120));
            if (scene == 2)
                for (int Y = 200; Y < 440; Y += 4)
                    for (int X = 230; X < 480; X += 4) P.fillRect(X,Y,2,2,Qt::black);
            if (scene == 3)
                for (int X = 100; X < 480; X += 9) P.fillRect(X,200,3,240,Qt::black);
            P.setOpacity(Opacity);
            P.drawImage(QPoint(152,278),Stamp(style));
            P.end();
            const auto Known = RecognizeMarks({0,Image,Image.size()},{M},{});
            QCOMPARE(Known.size(),1);
            const double Got = Known.first().strength_;
            QVERIFY2(std::abs(Got-Opacity) < .03,qPrintable(QString("%1 -> %2").arg(Opacity).arg(Got)));
        }
    }
    void partialBook()
    {
        detail::Seed C{};
        C.box_ = QRect(1,2,90,75);
        C.seed_ = 1200;
        C.density_ = .25;
        C.entropy_ = .93;
        C.jitter_ = .2;
        C.ratio_ = .3;
        C.parity_ = .2;
        QVERIFY(C.RepeatedBadge() && C.Accepted());
        C.ratio_ = .299;
        QVERIFY(!C.Accepted());
        C.ratio_ = 1;
        C.seed_ = 299;
        C.strength_ = .699;
        QVERIFY(!C.Accepted());
        C.strength_ = .7;
        QVERIFY(C.Accepted());
    }
    void denseRow()
    {
        // 굵은 글자가 1화소 간격으로 붙으면 윗변과 아랫변이 칸 테두리처럼 이어진다.
        const QRect Row(260,4,16*13-1,9);
        QList<MarkSample> Pages;
        for (int I = 0; I < 14; ++I) {
            QImage Image(700,500,QImage::Format_Grayscale8);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(Qt::black,3));
            Pen.drawRect(12,44,676,440);
            Pen.drawLine(40,70+I*23,650,96+I*17);
            Pen.setPen(Qt::NoPen);
            Pen.setBrush(Qt::black);
            for (int G = 0; G < 16; ++G) {
                const int X = Row.x()+G*13;
                Pen.drawRect(X,Row.y(),12,Row.height());
                Pen.fillRect(X+4+G%3,Row.y()+4,3,2+G%2,Qt::white);
            }
            Pen.end();
            Pages.append({I,Image,Image.size()});
        }
        const auto Marks = LearnMarks(Pages,{},{});
        QCOMPARE(Marks.size(),1);
        const QRectF Found(Marks.first().center_-QPointF(Marks.first().pattern_.width(),Marks.first().pattern_.height())/2.,
            Marks.first().pattern_.size());
        QVERIFY2(Found.left() <= Row.left()+4 && Found.right() >= Row.right()-4,
            qPrintable(QString("%1..%2").arg(Found.left()).arg(Found.right())));
        // 모든 장에 있는 칸 테두리(위 44화소)는 표식에 들어가지 않는다.
        QVERIFY(Found.bottom() < 40);
    }
    void unevenLetters()
    {
        // 스캔한 크기가 장마다 0.4%만 달라도 불투명한 글자의 획이 번져 농도가 낮게 배워진다.
        const auto Draw = [](int I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(QPen(Qt::gray,3));
            Pen.drawRect(16,130,660,820);
            Pen.drawLine(20,190+I*19,651,192+I*8);
            const double Size = 1+.0012*(I*37%7-3);
            Pen.scale(Size,Size);
            Pen.setPen(QPen(Qt::black,4));
            for (int G = 0; G < 22; ++G) {
                const int X = 14+G%11*21, Y = 14+G/11*30;
                switch ((G%11+G/11)%4) {
                case 0: Pen.drawLine(X,Y,X,Y+18); Pen.drawLine(X,Y+9,X+12,Y+9); break;
                case 1: Pen.drawEllipse(X,Y+2,13,15); break;
                case 2: Pen.drawLine(X,Y,X+12,Y+18); Pen.drawLine(X+12,Y,X,Y+18); break;
                default: Pen.drawRect(X,Y+3,12,13); Pen.drawLine(X+6,Y,X+6,Y+18);
                }
            }
            return Image;
        };
        QList<MarkSample> Pages;
        for (int I = 0; I < 14; ++I) Pages.append({I,Draw(I),{700,980}});
        auto Marks = LearnMarks(Pages,{},{});
        QCOMPARE(Marks.size(),1);
        QVERIFY(Marks.first().solid_ && !Marks.first().printed_);
        const auto Copy = Mark::Decode(Marks.first().Encode());
        QVERIFY(Copy && Copy->solid_);
        const auto Left = [&](const MarkRepair& R, const QImage& Image) {
            const auto& Shown = R.image_.isNull() ? Image : R.image_;
            int Count = 0;
            for (int Y = 4; Y < 90; ++Y)
                for (int X = 4; X < 270; ++X) Count += qGray(Shown.pixel(X,Y)) < 128 && !InHole(R,{X,Y});
            return Count;
        };
        for (int I : {1,5,8}) {
            const auto R = RepairMarks(Pages[I].image_,{},Marks,{});
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
            QVERIFY(R.image_.isNull());
            QCOMPARE(Left(R,Pages[I].image_),0);
        }
        // 같은 표식을 되살리려 하면 획이 남는다.
        Marks.first().solid_ = false;
        QVERIFY(RepairMarks(Pages[1].image_,{},Marks,{}).items_.first().residual_ > .3);
    }
    void separateHoles()
    {
        auto Holes = detail::Plane({80,40});
        auto Contacts = detail::Plane(Holes.size());
        for (int Y = 5; Y < 30; ++Y) {
            auto* Row = Holes.scanLine(Y);
            std::fill_n(Row+5,6,uchar(255));
            std::fill_n(Row+25,7,uchar(255));
            std::fill_n(Row+55,11,uchar(255));
        }
        Contacts.scanLine(12)[5] = Contacts.scanLine(12)[25] = 255;
        const auto Keep = detail::ProtectText(Holes,Contacts,{});
        QVERIFY(!Keep.isNull());
        QVERIFY(!Keep.constScanLine(12)[7] && Holes.constScanLine(12)[7]);
        QVERIFY(Keep.constScanLine(12)[27] && !Holes.constScanLine(12)[27]);
        QVERIFY(!Keep.constScanLine(12)[60] && Holes.constScanLine(12)[60]);
    }
    void textAndFill()
    {
        // 한 표식의 왼쪽 글자는 남겨 두고 오른쪽 빈 부분만 채워야 한다.
        auto M = Model(Badge);
        for (int Y = 26; Y < 50; ++Y) {
            for (int X = 51; X < 124; ++X) {
                if (X >= 75 && X < 102) continue;
                M.pattern_.setPixelColor(X,Y,QColor(110,110,110,215));
                M.mask_.scanLine(Y)[X] = M.hole_.scanLine(Y)[X] = 255;
            }
        }
        QImage Image(M.page_,QImage::Format_RGB32);
        Image.fill(Qt::white);
        QPainter P(&Image);
        for (int X : {36,45,54,63,72}) {
            P.fillRect(152+X,292,2,11,Qt::black);
            P.fillRect(152+X,299,5,2,Qt::black);
        }
        P.drawImage(152,278,M.pattern_);
        P.end();
        const auto Result = RepairMarks(Image,{},{M},{});
        QCOMPARE(Result.items_.size(),1);
        QCOMPARE(Result.items_.first().state_,MarkRepair::State::Text);
        QCOMPARE(Result.holes_.size(),1);
        const auto& Mask = Result.holes_.first().mask_;
        QVERIFY(!Mask.constScanLine(36)[65]);
        QVERIFY(Mask.constScanLine(36)[110]);
        QVERIFY(!Result.image_.isNull());
        QCOMPARE(Result.image_.pixel(217,314),Image.pixel(217,314));
    }
    void opaqueLetters()
    {
        const auto R = RepairMarks(Page(1,Outline),{},{Model(Outline)},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Restored);
        QVERIFY(!R.image_.isNull());
    }
    void darkBadgeOnPaper()
    {
        const auto R = RepairMarks(Page(1,Disk),{},{Model(Badge)},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
        QCOMPARE(R.holes_.size(),1);
        QVERIFY(R.image_.isNull());
    }
    void speechLine_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<int>("gap");
        QTest::newRow("black") << true << 3;
        QTest::newRow("white") << false << 3;
        QTest::newRow("too far") << true << 4;
    }
    void speechLine()
    {
        QFETCH(bool,dark);
        QFETCH(int,gap);
        // 구멍은 잘라 낸 상자의 왼쪽 끝에서 시작한다. 장을 넓게 보지 않으면
        // 가려진 글자 바로 앞의 세 글자를 하나도 볼 수 없다.
        auto M = Model(Outline);
        M.pattern_.fill(Qt::white);
        QPainter Logo(&M.pattern_);
        for (int X = 5; X < 165; X += 13) {
            Logo.fillRect(X,26,4,18,Qt::black);
            Logo.fillRect(X,39,9,4,Qt::black);
        }
        Logo.end();
        M.mask_.fill(255);
        M.hole_.fill(255);
        QImage Image(M.page_,QImage::Format_RGB32);
        Image.fill(dark ? Qt::white : Qt::black);
        QPainter P(&Image);
        for (int I = 0; I < 4; ++I) {
            const int X = 152-gap-5-10*I;
            P.fillRect(X,304,3,13,dark ? Qt::black : Qt::white);
            P.fillRect(X,314,6,3,dark ? Qt::black : Qt::white);
        }
        P.drawImage(152,278,M.pattern_);
        P.end();
        const auto R = RepairMarks(Image,{},{M},{});
        QCOMPARE(R.items_.size(),1);
        if (gap <= 3) {
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Text);
            QVERIFY(R.holes_.isEmpty());
            QVERIFY(R.image_.isNull());
        } else {
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
            QCOMPARE(R.holes_.size(),1);
        }
    }
    void hatching()
    {
        QImage Image(480,640,QImage::Format_RGB32);
        Image.fill(Qt::white);
        QPainter P(&Image);
        for (int X = 30; X < 560; X += 9) P.drawLine(X,200,X-120,430);
        P.drawImage(152,278,Stamp(Outline));
        P.end();
        const auto R = RepairMarks(Image,{},{Model(Outline)},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
        QCOMPARE(R.holes_.size(),1);
    }
    void darkEdition()
    {
        auto Book = Samples(Badge);
        Book[0].image_ = Page(1,Disk);
        Book[11].image_ = Page(2,Disk);
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        const auto Saved = Mark::Decode(Marks.first().Encode());
        QVERIFY(Saved);
        const auto Normal = RepairMarks(Book[1].image_,{},{*Saved},{});
        QCOMPARE(Normal.items_.first().state_,MarkRepair::State::Restored);
        for (int I : {0,11}) {
            const auto R = RepairMarks(Book[I].image_,{},{*Saved},{});
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
            QVERIFY(R.image_.isNull());
            QCOMPARE(R.holes_.size(),1);
            const auto& Hole = R.holes_.first().mask_;
            QVERIFY(!Hole.isNull());
            int Extra = 0;
            for (int Y = 0; Y < Hole.height(); ++Y)
                for (int X = 0; X < Hole.width(); ++X)
                    Extra += Hole.constScanLine(Y)[X] && !Saved->mask_.constScanLine(Y)[X];
            QVERIFY(Extra > 0);
        }
    }
    void learnedHalo()
    {
        QList<MarkSample> Book;
        for (int I = 0; I < 16; ++I) {
            const auto Image = LogoPage(I < 13 ? 0 : 1);
            Book.append({I,Image,Image.size()});
        }
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        for (int I = 13; I < 16; ++I) {
            const auto& Image = Book[I].image_;
            const auto R = RepairMarks(Image,{},Marks,{});
            int White = 0, Filled = 0;
            for (int Y = 0; Y < Image.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(Image.constScanLine(Y));
                for (int X = 0; X < Image.width(); ++X) {
                    if (qRed(Row[X]) != 255) continue;
                    ++White;
                    Filled += InHole(R,{X,Y});
                }
            }
            QVERIFY(White > 500);
            QVERIFY(Filled*100 >= White*98);
        }
    }
    void haloWithText()
    {
        const auto M = Logo();
        auto Image = LogoPage(1);
        QPainter P(&Image);
        for (int X : {201,218,235}) {
            P.fillRect(X,430,4,18,Qt::white);
            P.fillRect(X,443,9,5,Qt::white);
        }
        P.end();
        const auto R = RepairMarks(Image,{},{M},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Text);
        QVERIFY(!InHole(R,{248,438}));
        QVERIFY(!InHole(R,{253,438}));
        QVERIFY(InHole(R,{287,438}));
        if (!R.image_.isNull()) {
            QCOMPARE(R.image_.pixel(248,438),Image.pixel(248,438));
            QCOMPARE(R.image_.pixel(253,438),Image.pixel(253,438));
        }
    }
    void plainLogo()
    {
        const auto M = Logo();
        const auto R = RepairMarks(LogoPage(2),{},{M},{});
        QCOMPARE(R.holes_.size(),1);
        QCOMPARE(R.holes_.first().area_,QRect(250,410,300,60));
        QCOMPARE(R.holes_.first().mask_,M.hole_);
    }
    void haloAtBalloon_data()
    {
        QTest::addColumn<bool>("twoWords");
        QTest::newRow("between words") << true;
        QTest::newRow("at letter") << false;
    }
    void haloAtBalloon()
    {
        QFETCH(bool,twoWords);
        const auto M = Logo(twoWords);
        const auto R = RepairMarks(LogoPage(3,twoWords),{},{M},{});
        QCOMPARE(R.holes_.size(),1);
        const auto& Hole = R.holes_.first();
        QCOMPARE(Hole.area_,R.items_.first().area_);
        QCOMPARE(Hole.area_.size(),Hole.mask_.size());
        QVERIFY(Hole.area_.left() < 250);
        int Extra = 0;
        for (int Y = 0; Y < Hole.area_.height(); ++Y) {
            for (int X = 0; X < Hole.area_.width(); ++X) {
                if (!Hole.mask_.constScanLine(Y)[X]) continue;
                const QPoint P = Hole.area_.topLeft()+QPoint(X,Y);
                const auto Local = P-QPoint(250,410);
                if (M.hole_.rect().contains(Local) && M.hole_.constScanLine(Local.y())[Local.x()]) continue;
                // 경계가 낱말 사이면 흰 쪽을 전혀 넓히지 않는다. 획 바로 옆이면
                // 같은 합성 장에서 참고 구현의 가우시안 전이 폭이 16화소다.
                QVERIFY(P.x() < (twoWords ? 400 : 416));
                ++Extra;
            }
        }
        QVERIFY(Extra > 300);
    }
    void surfaces()
    {
        for (int Background = 0; Background < 4; ++Background) {
            QImage Image(480,640,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Painter(&Image);
            if (!Background) {
                for (int Y = 0; Y < 640; Y += 6)
                    for (int X = 0; X < 480; X += 6) Painter.fillRect(X,Y,2,2,Qt::black);
            } else if (Background == 1) {
                for (int X = 0; X < 480; X += 31) Painter.drawLine(X,225,X+35,403);
            } else if (Background == 2) {
                QLinearGradient G(0,0,480,0);
                G.setColorAt(0,Qt::green);
                G.setColorAt(1,Qt::red);
                Painter.fillRect(Image.rect(),G);
            } else {
                Painter.setPen(QPen(Qt::black,3));
                for (int X : {183,190,206,222,258,268,280}) {
                    Painter.drawLine(X,274,X,337);
                    Painter.drawLine(X,308,X+6,308);
                }
            }
            const auto Style = Background == 3 ? Disk : Outline;
            Painter.drawImage(152,278,Stamp(Style));
            Painter.end();
            const auto R = RepairMarks(Image,{}, {Model(Style)},{});
            QVERIFY(!R.items_.isEmpty());
            if (Background == 3) {
                QCOMPARE(R.items_.first().state_,MarkRepair::State::Partial);
                QCOMPARE(R.holes_.size(),1);
            } else {
                QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
                QCOMPARE(R.holes_.size(),1);
                QCOMPARE(R.holes_.first().mask_.size(),R.holes_.first().area_.size());
                QCOMPARE(R.holes_.first().mask_.format(),QImage::Format_Grayscale8);
            }
        }
    }
    void colors()
    {
        for (const auto Format : {QImage::Format_Grayscale8,QImage::Format_ARGB32_Premultiplied,QImage::Format_RGBA8888}) {
            auto Input = Page(1,Disk).convertToFormat(Format);
            const auto Space = Format == QImage::Format_Grayscale8 ?
                QColorSpace(QPointF(.3127,.329),QColorSpace::TransferFunction::Gamma,2.2f) : QColorSpace(QColorSpace::SRgb);
            QVERIFY(Space.isValid());
            Input.setColorSpace(Space);
            Input.setDotsPerMeterX(3937);
            const auto M = Model(Disk);
            const auto Result = RepairMarks(Input,{}, {M},{});
            QVERIFY(!Result.image_.isNull());
            QCOMPARE(Result.image_.format(),Format);
            QCOMPARE(Result.image_.size(),Input.size());
            QCOMPARE(Result.image_.colorSpace(),Input.colorSpace());
            QCOMPARE(Result.image_.dotsPerMeterX(),Input.dotsPerMeterX());
            const auto Area = Result.items_.first().area_;
            for (int Y = 0; Y < Input.height(); ++Y) {
                for (int X = 0; X < Input.width(); ++X) {
                    const auto U = QPoint(X,Y)-Area.topLeft();
                    if (!M.mask_.rect().contains(U) || !M.mask_.constScanLine(U.y())[U.x()])
                        QVERIFY(Input.pixel(X,Y) == Result.image_.pixel(X,Y));
                    QVERIFY(qAlpha(Input.pixel(X,Y)) == qAlpha(Result.image_.pixel(X,Y)));
                }
            }
        }
    }
    void persistence()
    {
        const auto M = Model(Disk);
        auto Value = M.Encode();
        const auto Copy = Mark::Decode(Value);
        QVERIFY(Copy);
        QCOMPARE(Copy->Encode(),Value);
        QCOMPARE(Copy->pattern_,M.pattern_);
        Value["version"] = 999;
        QVERIFY(!Mark::Decode(Value));
        Value = M.Encode();
        Value["h"] = INT_MAX;
        QVERIFY(!Mark::Decode(Value));
        Value = M.Encode();
        Value["data"] = QStringLiteral("broken");
        QVERIFY(!Mark::Decode(Value));
    }
    void cancel()
    {
        const auto Book = Samples(Badge);
        std::stop_source Source;
        Source.request_stop();
        QVERIFY(LearnMarks(Book,{},Source.get_token()).isEmpty());
        QVERIFY(RecognizeMarks(Book.first(),{Model(Badge)},Source.get_token()).isEmpty());
        QVERIFY(RepairMarks(Book.first().image_,{},{Model(Badge)},Source.get_token()).items_.isEmpty());
        QVERIFY(LearnMarks(Book.mid(0,3),{},{}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(ImageWatermarkMarksTest)
#include "tstImageWatermarkMarks.moc"
