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
#include <array>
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

    // 흰 몸통의 그림과 색 숫자, 그 아래의 붉은 글자
    QImage Kitten(bool Letters = true)
    {
        QImage Ink({156,116},QImage::Format_ARGB32_Premultiplied);
        Ink.fill(0);
        QPainter Draw(&Ink);
        Draw.setRenderHint(QPainter::Antialiasing);
        Draw.setPen(QPen(QColor(150,120,120),2));
        Draw.setBrush(QColor(250,248,248));
        Draw.drawEllipse(92,6,54,44);
        Draw.drawEllipse(100,46,42,22);
        const QColor Color[] = {QColor(70,170,190),QColor(190,210,30)};
        for (int G = 0; G < 4; ++G) {
            Draw.setPen(QPen(Color[G%3 != 0],13,Qt::SolidLine,Qt::RoundCap));
            if (G%3 == 0) Draw.drawLine(20+G*36,58,20+G*36,90);
            else { Draw.drawArc(10+G*36,54,22,22,-60*16,220*16); Draw.drawLine(12+G*36,92,32+G*36,92); }
        }
        Draw.setPen(QPen(QColor(230,60,40),3));
        for (int G = 0; Letters && G < 8; ++G) { Draw.drawLine(8+G*18,100,8+G*18,112); Draw.drawEllipse(12+G*18,101,8,9); }
        Draw.end();
        return Ink;
    }

    // 흰 몸통의 그림이 세 장에 두 장꼴로 옅게 찍힌 책. 표식 밑은 희거나 검거나 망점이다.
    namespace night
    {
        constexpr int Count = 90;
        constexpr QRect Place(262,842,156,116);
        enum Ground { White, Black, Tone };
        Ground Kind(int I) { return I%11 == 4 ? Black : I%9 == 5 ? Tone : White; }
        bool Marked(int I) { return I%3 != 0; }
        QImage Art(int I)
        {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(QColor(60,60,60),3));
            Pen.drawRect(16,150,660,640);
            Pen.drawLine(20,190+I*5,651,192+I*3);
            Pen.drawEllipse(QPoint(120+I*37%460,300+I*53%300),60+I*7%50,50+I*11%40);
            if (Kind(I) == Black) Pen.fillRect(180+I%7,800,400,180,QColor(35,23,23));
            else if (Kind(I) == Tone) {
                Pen.fillRect(180,800,400,180,QColor(205,205,205));
                for (int Y = 800; Y < 980; ++Y) for (int X = 180+Y%4/2*2; X < 580; X += 4) Pen.fillRect(X,Y,2,1,QColor(40,40,40));
            } else {
                Pen.drawLine(200+I%40,810,560-I%50,970);
                Pen.drawEllipse(QPoint(250+I*29%180,880),30+I%20,24);
            }
            Pen.end();
            return Image;
        }
        QImage Stamped(int I)
        {
            auto Image = Art(I);
            if (!Marked(I)) return Image;
            QPainter Pen(&Image);
            Pen.setOpacity(.33);
            Pen.drawImage(Place.topLeft(),Kitten());
            Pen.end();
            return Image;
        }
        const QList<MarkSample>& Book()
        {
            static const auto Pages = [] {
                QList<MarkSample> Result;
                for (int I = 0; I < Count; ++I) Result.append({I,Stamped(I),{700,980}});
                return Result;
            }();
            return Pages;
        }
        // 고르게 뽑은 장에서 배운 뒤 책 전체를 훑는다. 첫 값이 처음 배운 표식이다.
        const std::array<QList<Mark>,2>& Learned()
        {
            static const auto Marks = [] {
                QList<MarkSample> Spread;
                QList<MarkTrace> Traces;
                for (const auto& Page : Book()) Traces.append(TracePage(Page,{}));
                for (int I = 0; I < 16; ++I) Spread.append(Book()[I*(Count-1)/15]);
                const auto First = LearnMarks(Spread,{},{});
                return std::array{First,LearnRare(Traces,First,[&](const QList<int>& Pages, int Most) {
                    QList<MarkSample> Result;
                    const int N = qMin(Most,int(Pages.size()));
                    for (int I = 0; I < N; ++I) Result.append(Book()[Pages[I*(Pages.size()-1)/qMax(1,N-1)]]);
                    return Result;
                },{})};
            }();
            return Marks;
        }
    }

#include "UniqueLibs/document/imageWatermarkSites.inl"
    // 내장 로고를 왼쪽 아래에 옅게 찍은 책. 칸 테두리와 쪽 번호의 앞자리는 여러 장에서 같은 자리에 있다.
    namespace site
    {
        constexpr QSize Size(760,1080);
        QImage Art(int I, int Paper)
        {
            QImage Image(Size,QImage::Format_RGB32);
            Image.fill(qRgb(Paper,Paper,Paper));
            QPainter Pen(&Image);
            Pen.setPen(QPen(QColor(40,40,40),3));
            Pen.drawRect(60+I%2*40,40,640,I%3 ? 880 : 960);
            Pen.drawLine(70,90+I*31,690,140+I*17);
            Pen.drawEllipse(QPoint(170+I*47%420,300+I*83%420),50+I*13%70,40+I*7%50);
            if (I%5 == 2) Pen.fillRect(I%2 ? 0 : 80,900,400,180,QColor(24,24,24));
            else if (I%5 == 4) Pen.fillRect(0,880,300,200,QColor(150,150,150));
            Pen.setPen(QPen(I%5 == 2 ? Qt::white : Qt::black,3));
            if (I%2) {
                Pen.drawLine(30,1000,30,1024);
                Pen.drawEllipse(40+I*3%5,1000,12+I%4,24);
            }
            Pen.end();
            return Image;
        }
        // 견본은 너비 900 인 장에서 잰 것이다.
        QImage Stamped(int I, int Paper, double Scale, QRect* Place = nullptr, double Dense = 1)
        {
            auto Image = Art(I,Paper);
            auto Ink = QImage::fromData(QByteArray::fromBase64(Sites[0].pattern_)).convertToFormat(QImage::Format_ARGB32);
            for (int Y = 0; Dense != 1 && Y < Ink.height(); ++Y)
                for (int X = 0; X < Ink.width(); ++X) {
                    const auto C = Ink.pixel(X,Y);
                    Ink.setPixel(X,Y,qRgba(qRed(C),qGreen(C),qBlue(C),std::min(255,qRound(qAlpha(C)*Dense))));
                }
            const double U = Image.width()/900.*Scale;
            const QRectF Area(Sites[0].x_*U-Ink.width()*U/2,Image.height()-(1286-Sites[0].y_)*U-Ink.height()*U/2,Ink.width()*U,Ink.height()*U);
            QPainter Pen(&Image);
            Pen.setRenderHint(QPainter::SmoothPixmapTransform);
            Pen.drawImage(Area,Ink);
            Pen.end();
            if (Place) *Place = Area.toRect().intersected(Image.rect());
            return Image;
        }
    }

#include "UniqueLibs/document/imageWatermarkPlates.inl"
    // 구석에 옅게 얹은 판. 흑백으로 저장한 장에는 판도 흑백이다.
    QImage Plated(const QImage& Art, bool Tinted, QRect* Place = nullptr)
    {
        const int Side = qRound(Plates[0].side_*Art.width());
        const QRect Area(0,Art.height()-Side,Side,Side);
        auto Image = Art;
        QPainter Pen(&Image);
        Pen.setOpacity(Plates[0].amount_);
        Pen.drawImage(Area.topLeft(),QImage::fromData(QByteArray::fromBase64(Plates[0].picture_)).convertToFormat(QImage::Format_RGB32)
            .scaled(Area.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(Tinted ? QImage::Format_RGB32 : QImage::Format_Grayscale8));
        Pen.end();
        if (Place) *Place = Area;
        return Image;
    }

#include "UniqueLibs/document/imageWatermarkLogos.inl"
    // 표에는 그림이 없다. 덮을 모양 안을 가장 가까운 점의 색으로 칠한 로고를 지어 쓴다.
    QImage Emblem(const LogoData& Data)
    {
        const auto Raw = qUncompress(QByteArray::fromBase64(Data.probes_)), Bits = qUncompress(QByteArray::fromBase64(Data.hole_));
        struct Dot { int x_, y_; QRgb color_; };
        std::vector<Dot> Dots;
        for (qsizetype I = 0; I+6 <= Raw.size(); I += 6) {
            const auto* P = reinterpret_cast<const uchar*>(Raw.constData())+I;
            const int U = qint8(P[4]), V = 2*qint8(P[5]);
            const int Light = (std::max(std::abs(U),V)+std::min(255-std::abs(U),255+V))/2;
            const auto Byte = [](int Value) { return std::clamp(Value,0,255); };
            Dots.push_back({P[0]|P[1]<<8,P[2]|P[3]<<8,qRgb(Byte(Light+U),Byte(Light-U),Byte(Light-V))});
        }
        QImage Image(Data.width_,Data.height_,QImage::Format_ARGB32);
        Image.fill(0);
        for (int Y = 0; Y < Data.height_; ++Y)
            for (int X = 0; X < Data.width_; ++X) {
                if (!(Bits[Y*((Data.width_+7)/8)+X/8] & (0x80 >> X%8))) continue;
                const auto Far = [&](const Dot& D) { return (D.x_-X)*(D.x_-X)+(D.y_-Y)*(D.y_-Y); };
                Image.setPixel(X,Y,std::min_element(Dots.begin(),Dots.end(),[&](const Dot& A, const Dot& B) { return Far(A) < Far(B); })->color_);
            }
        return Image;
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
    void rareMarks()
    {
        // 로고는 모든 장에 있고, 다섯 장에 한 번은 글자가 옮겨 찍힌 판과 색 글줄이 함께 찍힌다.
        constexpr int Count = 110;
        const auto Rare = [](int I) { return I%5 == 2; };
        const auto Art = [](int I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(QColor(60,60,60),3));
            Pen.drawRect(16,150,660,640);
            Pen.drawLine(20,190+I*5,651,192+I*3);
            Pen.drawEllipse(QPoint(120+I*37%460,300+I*53%300),60+I*7%50,50+I*11%40);
            // 표식이 있는 귀퉁이까지 그림이 닿는 장
            if (I%7 == 0) Pen.fillRect(400+I*13%60,0,300,130,QColor(38,30,28));
            if (I%3 == 1) for (int L = 0; L < 9; ++L) Pen.drawLine(430+L*26+I%20,10,390+L*26+I%23,125);
            if (I%4 == 1) Pen.drawLine(20+I,800,300,960-I/2);
            Pen.end();
            return Image;
        };
        const auto Word = [](QPainter& Pen, QPoint At, int Letters) {
            for (int G = 0; G < Letters; ++G) {
                const int X = At.x()+G*17, Y = At.y();
                switch (G%4) {
                case 0: Pen.drawLine(X,Y,X,Y+16); Pen.drawLine(X,Y+8,X+11,Y+8); break;
                case 1: Pen.drawEllipse(X,Y+2,12,13); break;
                case 2: Pen.drawLine(X,Y,X+11,Y+16); Pen.drawLine(X+11,Y,X,Y+16); break;
                default: Pen.drawRect(X,Y+3,11,12); Pen.drawLine(X+5,Y,X+5,Y+16);
                }
            }
        };
        const auto Stamped = [&](int I) {
            auto Image = Art(I);
            QPainter Pen(&Image);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(Qt::NoPen);
            Pen.setBrush(QColor(120,120,120,70));
            Pen.drawEllipse(QRect(20,820,150,130));
            Pen.setBrush(Qt::NoBrush);
            Pen.setPen(QPen(QColor(70,70,70,130),3));
            Word(Pen,{36,900},7);
            Word(Pen,{36,922},7);
            Pen.setPen(QPen(QColor(0,150,40,120),3));
            Word(Pen,Rare(I) ? QPoint(48,850) : QPoint(80,878),4);
            if (Rare(I)) {
                Pen.setPen(QPen(QColor(90,120,118),2));
                Word(Pen,{450,40},11);
            }
            Pen.end();
            return Image;
        };
        QList<MarkSample> Book;
        QList<MarkTrace> Traces;
        for (int I = 0; I < Count; ++I) {
            Book.append({I,Stamped(I),{700,980}});
            Traces.append(TracePage(Book.back(),{}));
        }
        QList<MarkSample> Spread;
        for (int I = 0; I < 16; ++I) Spread.append(Book[I*(Count-1)/15]);
        const auto First = LearnMarks(Spread,{},{});
        QCOMPARE(First.size(),1);
        const auto Groups = detail::GroupPages(Traces,{});
        QVERIFY(std::any_of(Groups.cbegin(),Groups.cend(),[&](const auto& Group) {
            return Group.size() >= 12 && std::all_of(Group.cbegin(),Group.cend(),Rare);
        }));
        const auto Read = [&](const QList<int>& Pages, int Most) {
            QList<MarkSample> Result;
            const int N = qMin(Most,int(Pages.size()));
            for (int I = 0; I < N; ++I) Result.append(Book[Pages[I*(Pages.size()-1)/qMax(1,N-1)]]);
            return Result;
        };
        const auto Merge = [](QList<Mark> Old, const QList<Mark>& New) {
            for (const auto& M : New) { Old.removeIf([&](const Mark& K) { return K.id_ == M.id_; }); Old.append(M); }
            return Old;
        };
        // 표본에 판이 섞여 있었으므로 흔한 판도 다시 배우되, 먼저 배운 표식의 이름을 잇는다.
        const auto Marks = Merge(First,LearnRare(Traces,First,Read,{}));
        QCOMPARE(Marks.size(),3);
        QVERIFY(std::any_of(Marks.cbegin(),Marks.cend(),[&](const Mark& M) { return M.id_ == First.first().id_; }));
        // 다시 훑어도 새로 배울 것이 없다.
        QVERIFY(LearnRare(Traces,Marks,Read,{}).isEmpty());
        const auto Line = std::find_if(Marks.cbegin(),Marks.cend(),[](const Mark& M) { return M.center_.y() < 200; });
        QVERIFY(Line != Marks.cend() && Line->solid_ && !Line->printed_);
        for (int I : {2,7,12,22,42,97,3,6,14}) {
            const auto R = RepairMarks(Book[I].image_,{},Marks,{});
            const auto Clean = Art(I);
            const auto& Shown = R.image_.isNull() ? Book[I].image_ : R.image_;
            int Left = 0;
            for (int Y = 0; Y < 980; ++Y)
                for (int X = 0; X < 700; ++X) {
                    const auto A = Shown.pixel(X,Y), B = Clean.pixel(X,Y);
                    if (std::max({std::abs(qRed(A)-qRed(B)),std::abs(qGreen(A)-qGreen(B)),std::abs(qBlue(A)-qBlue(B))}) > 40)
                        Left += !InHole(R,{X,Y});
                }
            QVERIFY2(Left < 60,qPrintable(QString("page %1: %2 pixels").arg(I).arg(Left)));
        }
        // 다음 책에서도 이름을 서로 뺏거나 깨끗한 판을 섞인 판으로 바꾸지 않아야 표식이 불어나지 않는다.
        const auto Next = Merge(Marks,LearnMarks(Spread,Marks,{}));
        QCOMPARE(Next.size(),3);
        QVERIFY(LearnRare(Traces,Next,Read,{}).isEmpty());
    }
    void darkPages()
    {
        // 흰 몸통의 그림은 흰 종이 위에서 거의 보이지 않는다. 몇 장 안 되는 어두운 장에서 불투명도를 맞춰야
        // 검은 바탕과 망점에서도 흔적이 남지 않는다.
        using namespace night;
        const auto& Book = night::Book();
        const auto& [First,Marks] = Learned();
        QCOMPARE(First.size(),1);
        QCOMPARE(Marks.size(),1);
        QCOMPARE(Marks.first().id_,First.first().id_);
        int Dark = 0;
        for (int I = 0; I < Count; ++I) {
            const auto R = RepairMarks(Book[I].image_,{},Marks,{});
            QCOMPARE(R.items_.first().state_ != MarkRepair::State::Absent,Marked(I));
            if (!Marked(I)) { QVERIFY(R.image_.isNull() && R.holes_.isEmpty()); continue; }
            QVERIFY(!R.image_.isNull());
            const auto Clean = Art(I);
            double Sum = 0;
            int Seen = 0, Bad = 0;
            for (int Y = Place.top(); Y <= Place.bottom(); ++Y)
                for (int X = Place.left(); X <= Place.right(); ++X) {
                    if (InHole(R,{X,Y})) continue;
                    const int Off = std::abs(qGray(R.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y)));
                    Sum += Off;
                    Bad += Off > 24;
                    ++Seen;
                }
            Dark += Kind(I) != White;
            QVERIFY(Seen*10 > Place.width()*Place.height()*9);
            QVERIFY2(Sum < 4*Seen && Bad*100 < Seen,qPrintable(QString("page %1 kind %2: mean %3, %4 pixels").arg(I).arg(Kind(I)).arg(Sum/Seen).arg(Bad)));
        }
        QVERIFY(Dark >= 8);
    }
    void colourOnNoise()
    {
        // 거친 망점은 밝기의 윤곽을 덮지만, 흑백 그림에는 없는 표식의 색은 덮지 못한다.
        const auto Make = [](bool Rough, bool Stamped, int I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(QColor(60,60,60),3));
            Pen.drawRect(16,150,660,640);
            Pen.drawLine(20,190+I*19,651,192+I*31);
            if (Rough) {
                quint32 Seed = 77+I;
                for (int Y = 800; Y < 980; Y += 3)
                    for (int X = 180; X < 580; X += 3) {
                        Seed = Seed*1664525u+1013904223u;
                        Pen.fillRect(X,Y,3,3,Seed>>31 ? Qt::white : Qt::black);
                    }
            }
            if (Stamped) {
                Pen.setRenderHint(QPainter::Antialiasing);
                Pen.setOpacity(.2);
                const QColor Color[] = {QColor(70,170,190),QColor(190,210,30),QColor(230,60,40)};
                for (int G = 0; G < 6; ++G) {
                    Pen.setPen(QPen(Color[G%3],9));
                    G%2 ? Pen.drawEllipse(QRect(270+G*24,870,14,24)) : Pen.drawLine(278+G*24,866,274+G*24,898);
                }
            }
            Pen.end();
            return MarkSample{I,Image,{700,980}};
        };
        QList<MarkSample> Book;
        for (int I = 0; I < 12; ++I) Book.append(Make(false,true,I));
        const auto Marks = LearnMarks(Book,{},{});
        QCOMPARE(Marks.size(),1);
        for (int I = 20; I < 26; ++I) {
            QVERIFY2(RepairMarks(Make(true,true,I).image_,{},Marks,{}).items_.first().state_ != MarkRepair::State::Absent,qPrintable(QString::number(I)));
            const auto None = RepairMarks(Make(true,false,I).image_,{},Marks,{});
            QVERIFY2(None.items_.first().state_ == MarkRepair::State::Absent && None.image_.isNull(),qPrintable(QString::number(I)));
        }
    }
    void pastedOnCover()
    {
        // 본문에 옅게 찍은 그림을 표지에는 크기를 바꿔 불투명하게 붙인다. 한 장뿐이어도 배운 색으로 찾아 덮는다.
        const auto& Marks = night::Learned()[1];
        QCOMPARE(Marks.size(),1);
        const auto Cover = [](int Kind) {
            QImage Image(700,980,QImage::Format_RGB32);
            for (int Y = 0; Y < 980; ++Y)
                for (int X = 0; X < 700; ++X) Image.setPixel(X,Y,X+Y/3 < 420 ? qRgb(190+X%40/4,225,235) : qRgb(245,215+Y%50/5,200));
            QPainter Pen(&Image);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(QPen(QColor(30,30,60),3));
            for (int I = 0; I < 12; ++I) Pen.drawLine(40+I*55,300,160+I*41,700);
            // 표식의 색을 넓게 칠한 그림은 표식이 아니다.
            if (Kind == 1) for (int I = 0; I < 6; ++I) Pen.fillRect(60+I*100,360,100,260,I%2 ? QColor(70,170,190) : QColor(190,210,30));
            Pen.setRenderHint(QPainter::SmoothPixmapTransform);
            if (Kind == 2) Pen.drawImage(QRect(236,410,168,125),Kitten(false));
            Pen.end();
            return Image;
        };
        for (int Kind : {0,1}) QVERIFY2(!FindPasted(Cover(Kind),{},Marks.first(),{}),qPrintable(QString::number(Kind)));
        QVERIFY(!FindPasted(night::Stamped(1),{},Marks.first(),{}));
        const auto Plain = Cover(0), Pasted = Cover(2);
        const auto Found = FindPasted(Pasted,{},Marks.first(),{});
        QVERIFY(Found);
        MarkRepair R;
        R.holes_.append(*Found);
        int Ink = 0, Left = 0, Hole = 0;
        for (int Y = 0; Y < 980; ++Y)
            for (int X = 0; X < 700; ++X) {
                const auto A = Plain.pixel(X,Y), B = Pasted.pixel(X,Y);
                const bool Changed = std::max({std::abs(qRed(A)-qRed(B)),std::abs(qGreen(A)-qGreen(B)),std::abs(qBlue(A)-qBlue(B))}) > 24;
                const bool Covered = InHole(R,{X,Y});
                Ink += Changed;
                Left += Changed && !Covered;
                Hole += Covered;
            }
        QVERIFY2(Left*100 < Ink && Hole < 3*Ink,qPrintable(QString("%1 of %2 left, hole %3").arg(Left).arg(Ink).arg(Hole)));
    }
    void buriedInk()
    {
        // 거의 검은 바탕에 찍힌 검은 글자는 밝기 차이가 작아도 제자리에서만 나타난다.
        const auto Make = [](QColor Ground, bool Stamped, int I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(QColor(60,60,60),3));
            Pen.drawRect(16,150,660,640);
            Pen.drawLine(20,190+I*19,651,192+I*31);
            Pen.fillRect(12,0,300,110,Ground);
            if (Stamped) {
                Pen.setRenderHint(QPainter::Antialiasing);
                Pen.setPen(QPen(Qt::black,3));
                for (int G = 0; G < 6; ++G) G%2 ? Pen.drawEllipse(QRect(30+G*16,30,11,14)) : Pen.drawLine(34+G*16,26,31+G*16,46);
            }
            Pen.end();
            return MarkSample{I,Image,{700,980}};
        };
        QList<MarkSample> Book;
        for (int I = 0; I < 12; ++I) Book.append(Make(I%4 == 1 ? QColor(170,170,170) : QColor(Qt::white),true,I));
        const auto Marks = LearnMarks(Book,{},{});
        QCOMPARE(Marks.size(),1);
        const QColor Night(35,23,23);
        const auto Found = RepairMarks(Make(Night,true,20).image_,{},Marks,{});
        QVERIFY(Found.items_.first().state_ != MarkRepair::State::Absent);
        const auto None = RepairMarks(Make(Night,false,20).image_,{},Marks,{});
        QVERIFY(None.items_.first().state_ == MarkRepair::State::Absent && None.image_.isNull() && None.holes_.isEmpty());
    }
    void foreignMarks()
    {
        // 저장본에는 다른 책의 표식도 있다. 이 책에 찍히지 않은 표식은 자리가 같아도 아무 근거가 되지 않는다.
        enum Kind { Other, Stamp, Title };
        const auto Make = [](Kind What, int Count) {
            QList<MarkSample> Book;
            for (int I = 0; I < Count; ++I) {
                QImage Image(700,980,QImage::Format_RGB32);
                Image.fill(Qt::white);
                QPainter Pen(&Image);
                Pen.setPen(QPen(QColor(60,60,60),3));
                Pen.drawRect(16,150,660,640);
                Pen.drawLine(20,190+I*7,651,192+I*5);
                Pen.drawEllipse(QPoint(120+I*37%460,300+I*53%300),60+I*7%50,50+I*11%40);
                if (What != Title && I%5 < 2) for (int L = 0; L < 9; ++L) Pen.drawLine(430+L*26+I%20,10,390+L*26+I%23,125);
                Pen.setRenderHint(QPainter::Antialiasing);
                Pen.setPen(QPen(What == Title ? QColor(Qt::black) : QColor(90,120,118),What == Title ? 3 : 2));
                for (int G = 0; What == Other && G < 9; ++G) { Pen.drawEllipse(452+G*21,42,15,8); Pen.drawLine(452+G*21,55,467+G*21,49); }
                if (What == Title ? I%3 != 0 : What == Stamp && I%7 == 1)
                    for (int G = 0; G < 11; ++G) {
                        const int X = 450+G*17;
                        if (G%3 == 0) { Pen.drawLine(X,40,X,56); Pen.drawLine(X,48,X+11,48); }
                        else if (G%3 == 1) Pen.drawEllipse(X,42,12,13);
                        else { Pen.drawLine(X,40,X+11,56); Pen.drawLine(X+11,40,X,56); }
                    }
                Pen.end();
                Book.append({I,Image,{700,980}});
            }
            return Book;
        };
        const auto Foreign = LearnMarks(Make(Other,16),{},{});
        QCOMPARE(Foreign.size(),1);
        const auto Survey = [&](const QList<MarkSample>& Book, const QList<Mark>& Known) {
            QList<MarkTrace> Traces;
            for (const auto& S : Book) Traces.append(TracePage(S,{}));
            return LearnRare(Traces,Known,[&](const QList<int>& Pages, int Most) {
                QList<MarkSample> Result;
                const int N = qMin(Most,int(Pages.size()));
                for (int I = 0; I < N; ++I) Result.append(Book[Pages[I*(Pages.size()-1)/qMax(1,N-1)]]);
                return Result;
            },{});
        };
        // 빈 여백에 인쇄된 제목은 그 자리에 다른 책의 표식이 있었어도 표식이 아니다.
        const auto Printed = Make(Title,40);
        QVERIFY(Survey(Printed,{}).isEmpty());
        QVERIFY(Survey(Printed,Foreign).isEmpty());
        // 이름을 이어받으면 다른 책의 표식이 저장본에서 사라지고, 켜고 끈 선택까지 넘어온다.
        const auto New = Survey(Make(Stamp,80),Foreign);
        QCOMPARE(New.size(),1);
        QVERIFY(detail::SamePlace(New.first(),Foreign.first()));
        QVERIFY(New.first().id_ != Foreign.first().id_);
    }
    void runningHeads()
    {
        // 짝수 쪽과 홀수 쪽에 따로 인쇄된 면주와, 화의 첫머리마다 빈자리에 놓인 제목은 표식이 아니다.
        QList<MarkSample> Book;
        QList<MarkTrace> Traces;
        for (int I = 0; I < 40; ++I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(Qt::black,3));
            Pen.drawRect(16,130,660,700);
            Pen.drawLine(20,190+I*9,651,192+I*7);
            const int X = I%2 ? 40 : 480;
            for (int G = 0; G < 8; ++G) G%2 ? Pen.drawEllipse(X+G*20,40,13,15) : Pen.drawLine(X+G*20,38,X+G*20+12,56);
            Pen.end();
            Book.append({I,Image,{700,980}});
            Traces.append(TracePage(Book.back(),{}));
        }
        const auto Read = [&](const QList<int>& Pages, int Most) {
            QList<MarkSample> Result;
            for (int I : Pages.mid(0,Most)) Result.append(Book[I]);
            return Result;
        };
        QVERIFY(LearnRare(Traces,{},Read,{}).isEmpty());
        std::stop_source Source;
        Source.request_stop();
        QVERIFY(TracePage(Book.first(),Source.get_token()).cells_.empty());
        QVERIFY(LearnRare(Traces,{},Read,Source.get_token()).isEmpty());
    }
    void flatGrayInLogo()
    {
        // 그림이 섞인 둘레의 중간값이 로고의 평평한 회색과 같아도 그 줄을 칸선으로 빼지 않는다.
        QList<MarkSample> Book;
        for (int I = 0; I < 6; ++I) {
            QImage Image(700,980,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.setPen(QPen(Qt::black,3));
            Pen.drawLine(20,190+I*19,651,192+I*31);
            for (int X = 172; X < 270; ++X)
                if (X%5 < 4) Pen.fillRect(X,872,1,3,X%5 < 3 ? QColor(218,218,218) : QColor(140,140,140));
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(Qt::NoPen);
            Pen.setBrush(QColor(120,120,120,70));
            Pen.drawRect(QRect(24,866,140,50));
            Pen.setBrush(QColor(60,60,60,120));
            for (int G = 0; G < 6; ++G) G%2 ? Pen.drawEllipse(QRect(32+G*21,882,14,20)) : Pen.drawRect(QRect(32+G*21,882,8,20));
            Pen.end();
            Book.append({I,Image,{700,980}});
        }
        const auto Marks = LearnMarks(Book,{},{});
        QVERIFY(!Marks.isEmpty());
        const auto R = RepairMarks(Book[2].image_,{},Marks,{});
        QVERIFY(!R.image_.isNull());
        for (int Y = 869; Y < 879; ++Y)
            for (int X = 40; X < 150; ++X) QVERIFY2(InHole(R,{X,Y}) || qGray(R.image_.pixel(X,Y)) > 249,qPrintable(QString("%1,%2").arg(X).arg(Y)));
    }
    void knownSite_data()
    {
        QTest::addColumn<int>("Paper");
        QTest::addColumn<double>("Scale");
        QTest::addColumn<double>("Dense");
        QTest::newRow("white") << 255 << 1. << 1.;
        QTest::newRow("gray-large") << 216 << 1.13 << 1.;
        QTest::newRow("small") << 246 << .81 << 1.;
        QTest::newRow("dense") << 255 << 1. << 1.3;
    }
    void knownSite()
    {
        QFETCH(int,Paper);
        QFETCH(double,Scale);
        QFETCH(double,Dense);
        QRect Place;
        // 한 장만 보고도 찾고, 로고가 없는 장에서는 찾지 않는다.
        int Seen = 0;
        for (int I = 0; I < 10; ++I) {
            const auto Found = SeekSites(site::Stamped(I,Paper,Scale,&Place,Dense),site::Size,true,{});
            for (const auto& M : Found) {
                QVERIFY2(M.id_.startsWith(QStringLiteral("logo:마나토끼")),qPrintable(M.id_));
                QVERIFY(QLineF(M.center_,QRectF(Place).center()).length() < 4);
                ++Seen;
            }
            QVERIFY(Found.size() < 2);
            QVERIFY(SeekSites(site::Art(I,Paper),site::Size,true,{}).isEmpty());
        }
        QVERIFY2(Seen >= 7,qPrintable(QString::number(Seen)));
        // 여러 장이 있으면 그 책에 맞게 다듬어 원화를 되살린다.
        QList<MarkSample> Book;
        for (int I = 0; I < 16; ++I) Book.append({I,site::Stamped(I,Paper,Scale,nullptr,Dense),site::Size});
        const auto Marks = LearnMarks(Book,{},{});
        QCOMPARE(std::count_if(Marks.cbegin(),Marks.cend(),[](const Mark& M) { return M.id_.startsWith(QStringLiteral("logo:")); }),1);
        int Spotless = 0;
        for (const auto& S : std::as_const(Book)) {
            const auto Done = RepairMarks(S.image_,site::Size,Marks,{});
            QVERIFY(!Done.image_.isNull());
            const auto Clean = site::Art(S.page_,Paper);
            double Left = 0, Before = 0;
            int Digits = 0, Kept = 0;
            for (int Y = Place.top(); Y <= Place.bottom(); ++Y)
                for (int X = Place.left(); X <= Place.right(); ++X) {
                    const int Want = qGray(Clean.pixel(X,Y)), Is = qGray(Done.image_.pixel(X,Y));
                    Before += std::abs(qGray(S.image_.pixel(X,Y))-Want);
                    Left += InHole(Done,{X,Y}) ? 0 : std::abs(Is-Want);
                    if (S.page_%2 && S.page_%5 != 2 && Y > 1000 && Y < 1024 && X >= 29 && X <= 31) { ++Digits; Kept += Is < 110; }
                }
            // 견본보다 짙게 찍힌 책의 어두운 장에는 자국이 조금 더 남는다.
            QVERIFY2(Left < (Dense == 1 ? .25 : .45)*Before,qPrintable(QString("%1: %2 / %3").arg(S.page_).arg(Left).arg(Before)));
            Spotless += Left < .12*Before;
            QVERIFY2(Kept*10 >= Digits*9,qPrintable(QString("%1: %2 / %3").arg(S.page_).arg(Kept).arg(Digits)));
        }
        QVERIFY2(Spotless >= 8,qPrintable(QString::number(Spotless)));
    }
    void otherLogo()
    {
        // 내장 로고가 드물게 섞인 책에서 없는 장까지 지우지 않는다.
        QList<MarkSample> Book;
        for (int I = 0; I < 16; ++I) Book.append({I,I%8 ? site::Art(I,255) : site::Stamped(I,255,1),site::Size});
        const auto Marks = LearnMarks(Book,{},{});
        for (const auto& S : std::as_const(Book)) {
            if (S.page_%8 == 0) continue;
            const auto Done = RepairMarks(S.image_,site::Size,Marks,{});
            QVERIFY(Done.holes_.isEmpty());
            QVERIFY(Done.image_.isNull() || Done.image_ == S.image_);
        }
        std::stop_source Source;
        Source.request_stop();
        QVERIFY(SeekSites(Book.first().image_,site::Size,true,Source.get_token()).isEmpty());
    }
    void cornerPlate_data()
    {
        QTest::addColumn<bool>("Tinted");
        QTest::addColumn<QColor>("Paper");
        QTest::newRow("gray") << false << QColor(255,255,255);
        QTest::newRow("color") << true << QColor(255,255,255);
        QTest::newRow("color-on-yellow") << true << QColor(236,206,120);
        QTest::newRow("gray-on-blue") << false << QColor(120,170,226);
    }
    void cornerPlate()
    {
        QFETCH(bool,Tinted);
        QFETCH(QColor,Paper);
        for (int I = 0; I < 6; ++I) {
            auto Clean = site::Art(I,255);
            QPainter Pen(&Clean);
            Pen.setCompositionMode(QPainter::CompositionMode_Multiply);
            Pen.fillRect(Clean.rect(),Paper);
            Pen.end();
            QVERIFY(RepairPlates(Clean,{}).items_.isEmpty());
            QRect Place;
            const auto Page = Plated(Clean,Tinted,&Place);
            const auto Done = RepairPlates(Page,{});
            QCOMPARE(Done.items_.size(),1);
            QVERIFY(Done.items_.first().state_ == MarkRepair::State::Restored && Done.holes_.isEmpty());
            // 판의 색을 잘못 짚으면 되살린 자리에 색이 남거나 생긴다.
            double Before = 0, After = 0;
            for (int Y = Place.top(); Y <= Place.bottom(); ++Y)
                for (int X = Place.left(); X <= Place.right(); ++X) {
                    const auto Want = Clean.pixel(X,Y), Old = Page.pixel(X,Y), New = Done.image_.pixel(X,Y);
                    for (const int Shift : {0,8,16}) {
                        const auto Part = [Shift](QRgb C) { return int(C>>Shift & 255); };
                        Before += std::abs(Part(Old)-Part(Want));
                        After += std::abs(Part(New)-Part(Want));
                    }
                }
            QVERIFY2(After < .12*Before,qPrintable(QString("%1: %2 / %3").arg(I).arg(After).arg(Before)));
        }
    }
    void colorLogo_data()
    {
        QTest::addColumn<int>("Site");
        QTest::addColumn<double>("Veil");
        for (int I = 0; I < int(std::size(LogoTable)); ++I) {
            QTest::addRow("%d",I) << I << .22;
            if (LogoTable[I].radius_ <= 0) continue;
            QTest::addRow("%d-faint",I) << I << .09;
            QTest::addRow("%d-dark",I) << I << .44;
        }
    }
    void colorLogo()
    {
        QFETCH(int,Site);
        QFETCH(double,Veil);
        const auto& Data = LogoTable[Site];
        const auto Clean = site::Art(1,255);
        QVERIFY(RepairLogos(Clean,{}).items_.isEmpty());
        const double Unit = Data.unit_*Clean.width();
        const QPointF At(300,700);
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(0,0,0,qRound(Veil*255)));
        Pen.drawEllipse(At+QPointF(Data.discX_+.5,Data.discY_+.5)*Unit,Data.radius_*Unit,Data.radius_*Unit);
        Pen.drawImage(QRectF(At,QSizeF(Data.width_,Data.height_)*Unit),Emblem(Data));
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.items_.size(),1);
        QCOMPARE(Done.items_.first().mark_,QStringLiteral("logo:")+QString::fromUtf8(Data.name_));
        // 그림은 구멍이 모두 덮고, 뒤에 깔린 원은 되살린다. 구멍을 한 색으로 메웠으면 그것도 원화와 같아야 한다.
        int Wrong = 0, Inside = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                if (Page.pixel(X,Y) == Clean.pixel(X,Y)) continue;
                ++Inside;
                Wrong += !InHole(Done,{X,Y}) && std::abs(qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y))) > 12;
            }
        QVERIFY2(Wrong*50 < Inside,qPrintable(QString("%1 / %2").arg(Wrong).arg(Inside)));
    }
    void blankLogo_data()
    {
        QTest::addColumn<int>("Site");
        QTest::addColumn<int>("Paper");
        QTest::addColumn<int>("Scene"); // 0 빈 종이, 1 로고를 지나는 선, 2 두 색으로 갈린 종이
        // 가로로 긴 판은 색이 왼쪽 그림에만 있다. 색 점만으로 그린 시험 그림으로는 오른쪽 끝의 자리까지 맞출 수 없어 뺀다.
        for (int I = 0; I < int(std::size(LogoTable)); ++I)
            if (LogoTable[I].width_ < 2*LogoTable[I].height_) QTest::addRow("white-%d",I) << I << 255 << 0;
        QTest::newRow("gray") << 0 << 150 << 0;
        QTest::newRow("line") << 0 << 255 << 1;
        QTest::newRow("line-gray") << 3 << 170 << 1;
        QTest::newRow("split") << 0 << 255 << 2;
    }
    void blankLogo()
    {
        // 빈 종이에 붙인 로고는 AI 를 부르지 않고 종이 색으로 메운다. 그림이 걸쳐 있으면 AI 에 맡긴다.
        QFETCH(int,Site);
        QFETCH(int,Paper);
        QFETCH(int,Scene);
        const auto& Data = LogoTable[Site];
        QImage Page(site::Size,QImage::Format_RGB32);
        Page.fill(qRgb(Paper,Paper,Paper));
        const double Unit = Data.unit_*Page.width();
        const QPointF At(300,700);
        const auto Middle = At+QPointF(Data.width_,Data.height_)*Unit/2;
        // 덮을 자리는 잉크보다 몇 화소 넓게 땄다.
        const auto Whole = Emblem(Data);
        auto Ink = Whole;
        for (int Y = 0; Y < Ink.height(); ++Y)
            for (int X = 0; X < Ink.width(); ++X)
                for (const auto Step : {QPoint(3,0),QPoint(-3,0),QPoint(0,3),QPoint(0,-3)})
                    if (const auto P = QPoint(X,Y)+Step; !Whole.rect().contains(P) || !qAlpha(Whole.pixel(P))) Ink.setPixel(X,Y,0);
        QPainter Pen(&Page);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        if (Scene == 1) {
            Pen.setPen(QPen(Qt::black,3));
            Pen.drawLine(Middle-QPointF(280,200),Middle+QPointF(280,200));
        }
        if (Scene == 2) Pen.fillRect(QRectF(0,0,Middle.x(),Page.height()),QColor(Paper-16,Paper-16,Paper-16));
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(0,0,0,56));
        Pen.drawEllipse(At+QPointF(Data.discX_+.5,Data.discY_+.5)*Unit,Data.radius_*Unit,Data.radius_*Unit);
        Pen.drawImage(QRectF(At,QSizeF(Data.width_,Data.height_)*Unit),Ink);
        Pen.end();
        QByteArray Bytes;
        QBuffer Buffer(&Bytes);
        QVERIFY(Buffer.open(QIODevice::WriteOnly) && Page.save(&Buffer,"JPG",93));
        const auto Seen = QImage::fromData(Bytes,"JPG").convertToFormat(QImage::Format_RGB32);
        const auto Done = RepairLogos(Seen,{});
        QCOMPARE(Done.items_.size(),1);
        QCOMPARE(Done.holes_.size(),Scene ? 1 : 0);
        QCOMPARE(Done.painted_.size(),Scene ? 0 : 1);
        if (Scene) return;
        QCOMPARE(Done.items_.first().state_,MarkRepair::State::Restored);
        int Left = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                const auto C = Done.image_.pixel(X,Y);
                Left += std::max({std::abs(qRed(C)-Paper),std::abs(qGreen(C)-Paper),std::abs(qBlue(C)-Paper)}) > 12;
            }
        QVERIFY2(Left <= 20,qPrintable(QString::number(Left)));
    }
    void beneathLogo()
    {
        // 색 로고를 붙인 장에도 그 책의 옅은 표식이 제자리에 찍혀 있다. 구멍 밖으로 비치는 만큼 되살린다.
        QList<MarkSample> Book;
        QRect Place;
        for (int I = 0; I < 16; ++I) Book.append({I,site::Stamped(I,255,1,&Place),site::Size});
        const auto Marks = LearnMarks(Book,{},{});
        const auto Known = std::find_if(Marks.cbegin(),Marks.cend(),[](const Mark& M) { return M.id_.startsWith(QStringLiteral("logo:")); });
        QVERIFY(Known != Marks.cend());
        const QRect Core(Place.left()+Place.width()/3,Place.top()+Place.height()/4,Place.width()/2,Place.height()/2);
        MarkHole Hole{Core,QImage(Core.size(),QImage::Format_Grayscale8)};
        Hole.mask_.fill(255);
        int Restored = 0;
        for (const bool Marked : {false,true})
            for (int I = 0; I < 16; ++I) {
                const auto Clean = site::Art(I,255);
                auto Page = Marked ? site::Stamped(I,255,1) : Clean;
                QPainter Pen(&Page);
                Pen.fillRect(Core,QColor(230,90,80));
                Pen.end();
                const auto Before = Page;
                const auto Area = RepairBeneath(Page,site::Size,*Known,{Hole},{});
                if (!Area) {
                    QVERIFY(Page == Before);
                    continue;
                }
                QVERIFY2(Marked,qPrintable(QString::number(I)));
                ++Restored;
                // 이미 메웠거나 AI 가 채울 자리는 건드리지 않는다.
                QCOMPARE(Page.copy(Core),Before.copy(Core));
                double Left = 0, All = 0;
                const auto Rim = Core.adjusted(-3,-3,3,3);
                for (int Y = Place.top(); Y <= Place.bottom(); ++Y)
                    for (int X = Place.left(); X <= Place.right(); ++X) {
                        if (Rim.contains(X,Y)) continue;
                        const int Want = qGray(Clean.pixel(X,Y));
                        All += std::abs(qGray(Before.pixel(X,Y))-Want);
                        Left += std::abs(qGray(Page.pixel(X,Y))-Want);
                    }
                QVERIFY2(Left < .35*All,qPrintable(QString("%1: %2 / %3").arg(I).arg(Left).arg(All)));
            }
        QVERIFY2(Restored >= 12,qPrintable(QString::number(Restored)));
        std::stop_source Source;
        Source.request_stop();
        auto Page = Book[0].image_;
        QVERIFY(!RepairBeneath(Page,site::Size,*Known,{Hole},Source.get_token()) && Page == Book[0].image_);
    }
    void panelRules()
    {
        // 여러 장에서 같은 자리에 있는 칸 테두리는 표식이 아니다. 로고를 가로지르는 선은 걷어 내고 로고는 남긴다.
        const auto Framed = [](const QImage& Ink) {
            Mark M;
            M.page_ = {900,1286};
            M.id_ = QStringLiteral("framed");
            M.center_ = {200,1100};
            M.pattern_ = QImage(200,160,QImage::Format_RGBA8888);
            M.pattern_.fill(0);
            QPainter Pen(&M.pattern_);
            if (!Ink.isNull()) Pen.drawImage(20,20,Ink);
            Pen.fillRect(98,0,2,160,QColor(20,20,20,220));
            Pen.fillRect(98,130,102,2,QColor(20,20,20,220));
            Pen.end();
            M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8);
            M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
            M.hole_ = M.mask_;
            return M;
        };
        auto Frame = Framed({});
        QVERIFY(!detail::ClearRules(Frame));
        auto Mixed = Framed(Stamp(Badge));
        const auto Old = Mixed.pattern_;
        QVERIFY(detail::ClearRules(Mixed));
        for (int Y = 0; Y < 160; ++Y)
            for (int X = 0; X < 200; ++X) {
                const bool Line = (X >= 95 && X <= 102) || (X >= 95 && Y >= 127 && Y <= 134);
                const int Alpha = qAlpha(Mixed.pattern_.pixel(X,Y));
                if (!Line) QCOMPARE(Alpha,qAlpha(Old.pixel(X,Y)));
                else if (Y < 18 || Y > 136) QVERIFY2(Alpha < 20,qPrintable(QString("%1,%2").arg(X).arg(Y)));
            }
        // 글자를 두른 테두리는 로고의 일부다. 가지런한 획도 선으로 보지 않는다.
        for (const int Style : {Badge,Disk,Letters,Outline,Shadow,Scan}) {
            auto M = Model(Style);
            if (Style == Scan) {
                QPainter Pen(&M.pattern_);
                Pen.setPen(QPen(QColor(32,32,32,215),2));
                Pen.drawRect(3,14,167,46);
                Pen.end();
                M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8);
                M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
                M.hole_ = M.mask_;
            }
            const auto Pattern = M.pattern_;
            QVERIFY(detail::ClearRules(M));
            QVERIFY2(M.pattern_ == Pattern,qPrintable(QString::number(Style)));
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
