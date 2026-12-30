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
        QImage Stamped(int I, int Paper, double Scale, QRect* Place = nullptr, double Dense = 1, double Narrow = 1)
        {
            auto Image = Art(I,Paper);
            auto Ink = QImage::fromData(QByteArray::fromBase64(Sites[0].pattern_)).convertToFormat(QImage::Format_ARGB32);
            for (int Y = 0; Dense != 1 && Y < Ink.height(); ++Y)
                for (int X = 0; X < Ink.width(); ++X) {
                    const auto C = Ink.pixel(X,Y);
                    Ink.setPixel(X,Y,qRgba(qRed(C),qGreen(C),qBlue(C),std::min(255,qRound(qAlpha(C)*Dense))));
                }
            const double U = Image.width()/900.*Scale;
            const QRectF Area(Sites[0].x_*U-Ink.width()*Narrow*U/2,Image.height()-(1286-Sites[0].y_)*U-Ink.height()*U/2,Ink.width()*Narrow*U,Ink.height()*U);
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

    template<class Shape> detail::Layer Bars(QSize Size, float Alpha, float Tone, const Shape& Covered)
    {
        detail::Layer Ink{Size,std::vector<std::array<float,4>>(size_t(Size.width())*Size.height())};
        for (int Y = 0; Y < Size.height(); ++Y)
            for (int X = 0; X < Size.width(); ++X)
                if (Covered(X,Y)) Ink.data_[size_t(Y)*Size.width()+X] = {Alpha,Alpha*Tone,Alpha*Tone,Alpha*Tone};
        return Ink;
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

    // 표식이 없는 원본과 다르면서 AI 에 맡기지도 않은 화소의 수
    int Traces(const MarkRepair& R, const QImage& Marked, const QImage& Clean, int Limit = 12)
    {
        const auto& Shown = R.image_.isNull() ? Marked : R.image_;
        int Count = 0;
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X) {
                const auto A = Shown.pixel(X,Y), B = Clean.pixel(X,Y);
                const int Off = std::max({std::abs(qRed(A)-qRed(B)),std::abs(qGreen(A)-qGreen(B)),std::abs(qBlue(A)-qBlue(B))});
                Count += Off > Limit && !InHole(R,{X,Y});
            }
        return Count;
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
                for (int X = 4; X < 270; ++X) Count += qGray(Shown.pixel(X,Y)) < 243 && !InHole(R,{X,Y});
            return Count;
        };
        for (int I : {1,5,8}) {
            const auto R = RepairMarks(Pages[I].image_,{},Marks,{});
            QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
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
    void textAndFill_data()
    {
        QTest::addColumn<bool>("logo");
        QTest::newRow("site logo") << true;
        QTest::newRow("unknown mark") << false;
    }
    void textAndFill()
    {
        QFETCH(bool,logo);
        // 사이트 로고면 되살릴 수 없는 두 조각을 글자가 닿은 왼쪽 것까지 채우고, 조각 밖의 글자는 되살린 그대로 둔다.
        // 되풀이되는 자리에서 배웠을 뿐인 표식은 쪽마다 실리는 작품 제목일 수 있으므로 글자가 닿은 조각을 남긴다.
        auto M = Model(Badge);
        if (logo) M.id_ = QStringLiteral("logo:badge");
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
        QCOMPARE(Result.items_.first().state_,logo ? MarkRepair::State::Partial : MarkRepair::State::Text);
        QCOMPARE(Result.holes_.size(),1);
        QCOMPARE(InHole(Result,{217,314}),logo);
        QVERIFY(InHole(Result,{262,314}));
        if (!logo) QCOMPARE(Result.image_.pixel(217,314),Image.pixel(217,314));
        QVERIFY(!InHole(Result,{189,297}));
        QVERIFY(!Result.image_.isNull());
        QVERIFY(qGray(Result.image_.pixel(189,297)) < 60);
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
        QCOMPARE(Traces(R,Page(1,Disk),Page(1,-1)),0);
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
        M.id_ = QStringLiteral("logo:outline");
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
        // 대사가 닿았다고 로고를 남기지 않는다. 로고의 잉크는 끝까지 채운다.
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
        QCOMPARE(R.holes_.size(),1);
        QVERIFY(InHole(R,{237,317}));
        QVERIFY(InHole(R,{153,317}));
        for (int I = 0; I < 4; ++I) QVERIFY(!InHole(R,{153-gap-5-10*I,315}));
    }
    void numberOverSolidLogo()
    {
        // 불투명한 로고의 글자 위에 쪽 번호가 닿아 있다. 로고는 지우고 번호의 화소는 그대로 둔다.
        auto M = Model(Outline);
        M.id_ = QStringLiteral("logo:solid");
        M.pattern_.fill(Qt::transparent);
        QPainter Logo(&M.pattern_);
        for (int X = 10; X < 160; X += 13) Logo.fillRect(X,20,7,24,QColor(180,40,30));
        Logo.end();
        M.solid_ = true;
        M.mask_.fill(0);
        for (int Y = 0; Y < M.pattern_.height(); ++Y)
            for (int X = 0; X < M.pattern_.width(); ++X) if (qAlpha(M.pattern_.pixel(X,Y))) M.mask_.scanLine(Y)[X] = 255;
        M.hole_ = detail::Expand(M.mask_,8,8);
        QImage Image(M.page_,QImage::Format_RGB32);
        Image.fill(Qt::white);
        QPainter P(&Image);
        // 번호의 아래 끝이 로고의 잉크에서 다섯 화소 위에 있다.
        for (int I = 0; I < 3; ++I) {
            P.fillRect(170+11*I,278,3,14,Qt::black);
            P.fillRect(170+11*I,290,7,3,Qt::black);
        }
        P.drawImage(152,278,M.pattern_);
        P.end();
        const auto R = RepairMarks(Image,{},RecognizeMarks({0,Image,Image.size()},{M},{}),{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
        for (int Y = 278; Y < 278+M.pattern_.height(); ++Y)
            for (int X = 152; X < 152+M.pattern_.width(); ++X) {
                const auto Pixel = Image.pixel(X,Y);
                if (qRed(Pixel) > 150 && qGreen(Pixel) < 90) QVERIFY2(InHole(R,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
                if (qGray(Pixel) < 40) QVERIFY2(!InHole(R,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
            }
    }
    void repeatedTitle()
    {
        // 잡지가 쪽마다 같은 자리에 싣는 작품 제목도 되풀이되므로 배운다. 견본의 획이 그 장의 제목과 겹치면 지우지 않는다.
        auto M = Model(Outline);
        M.pattern_.fill(Qt::white);
        QPainter Title(&M.pattern_);
        for (int X = 5; X < 165; X += 13) {
            Title.fillRect(X,26,4,18,Qt::black);
            Title.fillRect(X,39,9,4,Qt::black);
        }
        Title.end();
        M.mask_.fill(255);
        M.hole_.fill(255);
        QImage Image(M.page_,QImage::Format_RGB32);
        Image.fill(Qt::white);
        QPainter P(&Image);
        // 제목이 견본보다 왼쪽에서 시작해 이어진다.
        for (int I = 0; I < 4; ++I) {
            P.fillRect(144-10*I,304,3,13,Qt::black);
            P.fillRect(144-10*I,314,6,3,Qt::black);
        }
        P.drawImage(152,278,M.pattern_);
        P.end();
        const auto R = RepairMarks(Image,{},{M},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Text);
        QVERIFY(R.holes_.isEmpty());
        QVERIFY(R.image_.isNull());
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
            // 짙은 판은 배운 옅은 판보다 넓다. 그 테두리까지 남지 않아야 한다.
            QCOMPARE(Traces(R,Book[I].image_,Page(I ? 2 : 1,-1)),0);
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
    void haloWithText_data()
    {
        QTest::addColumn<bool>("logo");
        QTest::newRow("site logo") << true;
        QTest::newRow("unknown mark") << false;
    }
    void haloWithText()
    {
        QFETCH(bool,logo);
        auto M = Logo();
        if (logo) M.id_ = QStringLiteral("logo:halo");
        auto Image = LogoPage(1);
        QPainter P(&Image);
        for (int X : {201,218,235}) {
            P.fillRect(X,430,4,18,Qt::white);
            P.fillRect(X,443,9,5,Qt::white);
        }
        P.end();
        const auto R = RepairMarks(Image,{},{M},{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,logo ? MarkRepair::State::Covered : MarkRepair::State::Text);
        // 로고는 대사 바로 곁의 획까지 채우고 대사는 한 화소도 가리지 않는다. 무엇인지 모르는 표식은 대사에 걸린 획을 그대로 둔다.
        QCOMPARE(InHole(R,{253,438}),logo);
        if (!logo && !R.image_.isNull()) QCOMPARE(R.image_.pixel(253,438),Image.pixel(253,438));
        QVERIFY(InHole(R,{287,438}));
        for (int Y = 430; Y < 448; ++Y)
            for (int X = 200; X < 245; ++X) {
                QVERIFY2(!InHole(R,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
                if (!R.image_.isNull()) QCOMPARE(R.image_.pixel(X,Y),Image.pixel(X,Y));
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
    void movedSite()
    {
        // 모서리를 바꿔 찍거나, 띠처럼 위아래 가운데에 찍은 책.
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Sites[0].pattern_));
        QVERIFY(!Ink.isNull());
        for (const int Anchor : {0,1,2,5,6}) {
            QImage Page(900,1286,QImage::Format_RGB32);
            Page.fill(qRgb(238,226,216));
            const int X = (Page.width()-Ink.width())*(Anchor%4)/2;
            const int Y = Anchor < 3 ? 0 : Page.height()-Ink.height();
            QPainter Pen(&Page);
            Pen.drawImage(X,Y,Ink);
            Pen.end();
            const auto Marks = SeekSites(Page,Page.size(),true,{});
            QCOMPARE(Marks.size(),1);
            QCOMPARE(Marks.front().anchor_,Anchor);
            const auto& Stamp = Marks.front();
            QVERIFY(Stamp.source_);
            QCOMPARE(Stamp.source_->id_,Stamp.id_);
            QVERIFY(!Stamp.source_->source_);
            const auto Frame = Stamp.frame_.translated(Stamp.center_-QRectF(Stamp.pattern_.rect()).center());
            QVERIFY(QLineF(Frame.center(),QRectF(X,Y,Ink.width(),Ink.height()).center()).length() < 3);
            QVERIFY(QLineF(Stamp.center_,QRectF(X,Y,Ink.width(),Ink.height()).center()).length() < 3);
        }
    }
    void layeredSite()
    {
        // 같은 위치에서 두 판의 획이 모두 보이면 원래 자리의 표식 하나만 넘긴다.
        const auto Face = QImage::fromData(QByteArray::fromBase64(Sites[9].pattern_));
        const auto Stamp = QImage::fromData(QByteArray::fromBase64(Sites[51].pattern_));
        QVERIFY(!Face.isNull() && !Stamp.isNull());
        QImage Page(750,1080,QImage::Format_RGB32);
        Page.fill(Qt::white);
        QPainter Pen(&Page);
        Pen.drawImage(2,960,Face.scaled(145,120,Qt::IgnoreAspectRatio,Qt::SmoothTransformation));
        Pen.drawImage(0,Page.height()-Stamp.height(),Stamp);
        Pen.end();
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        QCOMPARE(Marks.size(),1);
        QVERIFY(Marks.front().id_.startsWith(QStringLiteral("logo:마나토끼#")));
    }
    void floatingSite()
    {
        // 긴 장의 같은 열에 같은 표식이 두 번 찍혀도 각각 찾는다.
        const auto* Strip = std::find_if(std::begin(Sites),std::end(Sites),[](const SiteData& S) {
            return S.anchor_ == 3 && S.fixed_ && S.columns_[0] > 0;
        });
        QVERIFY(Strip != std::end(Sites));
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Strip->pattern_));
        QVERIFY(!Ink.isNull());
        QImage Page(Strip->reference_,2650,QImage::Format_RGB32);
        Page.fill(Qt::white);
        QPainter Pen(&Page);
        const int X = Strip->columns_[0]-Ink.width()/2;
        for (const int Y : {377,2314}) Pen.drawImage(X,Y,Ink);
        Pen.end();
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        for (const int Y : {377,2314})
            QVERIFY(std::any_of(Marks.cbegin(),Marks.cend(),[&](const Mark& M) {
                return M.anchor_ == 3 && QLineF(M.center_,QRectF(X,Y,Ink.width(),Ink.height()).center()).length() < 2;
            }));
    }
    void landscapeSite()
    {
        // 가로로 긴 두 쪽짜리 스캔의 고정 크기 글자도 검사한다.
        const auto* Strip = std::find_if(std::begin(Sites),std::end(Sites),[](const SiteData& S) {
            return S.anchor_ == 0 && S.fixed_;
        });
        QVERIFY(Strip != std::end(Sites));
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Strip->pattern_));
        QVERIFY(!Ink.isNull());
        QImage Page(Strip->reference_,720,QImage::Format_RGB32);
        Page.fill(Qt::white);
        const auto Pos = (QPointF(Strip->x_,Strip->y_)-QRectF(Ink.rect()).center()).toPoint();
        QPainter Pen(&Page);
        Pen.drawImage(Pos,Ink);
        Pen.end();
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        QVERIFY(std::any_of(Marks.cbegin(),Marks.cend(),[&](const Mark& M) {
            return M.anchor_ == 0 && QLineF(M.center_,QRectF(Pos,Ink.size()).center()).length() < 2;
        }));
    }
    void siteVariants_data()
    {
        QTest::addColumn<int>("Number");
        for (int N : {67,96,97}) QTest::newRow(qPrintable(QString::number(N))) << N;
    }
    void siteVariants()
    {
        // 위치가 겹쳐도 실제 찍힌 판을 찾는다. 투구 그림은 주소가 다른 두 판을 모두 쓴다.
        QFETCH(int,Number);
        QVERIFY(Number > 0 && Number <= int(std::size(Sites)));
        const auto& Site = Sites[Number-1];
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Site.pattern_));
        QVERIFY(!Ink.isNull());
        QImage Page(Site.reference_,1286,QImage::Format_RGB32);
        Page.fill(Qt::white);
        QPainter Pen(&Page);
        Pen.drawImage((QPointF(Site.x_,Site.y_)-QRectF(Ink.rect()).center()).toPoint(),Ink);
        Pen.end();
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        QCOMPARE(Marks.size(),1);
        QCOMPARE(Marks.front().id_,QStringLiteral("logo:%1#%2").arg(QString::fromUtf8(Site.name_)).arg(Number));
    }
    void helmetColumn_data()
    {
        QTest::addColumn<bool>("Slope");
        QTest::newRow("gray") << false;
        QTest::newRow("slope") << true;
    }
    void helmetColumn()
    {
        // 훈련 원본의 칸 선이 없는 인쇄를 양옆의 밝기로 대신한다.
        QFETCH(bool,Slope);
        const auto& Site = Sites[95];
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Site.pattern_));
        const auto At = (QPointF(Site.x_,Site.y_)-QRectF(Ink.rect()).center()).toPoint();
        QImage Page(Site.reference_,1286,QImage::Format_RGB32);
        Page.fill(QColor(184,184,184));
        const auto Tone = [&](int X, int Y) { return Slope ? 125+(X+Y)/3 : 184; };
        for (int Y = 0; Y < Ink.height(); ++Y)
            for (int X = 0; X < Ink.width(); ++X) {
                const int V = Tone(X,Y);
                Page.setPixel(At+QPoint(X,Y),qRgb(V,V,V));
            }
        QPainter Pen(&Page);
        Pen.drawImage(At,Ink);
        Pen.end();
        for (int Y = 0; Y < Ink.height(); ++Y) {
            const int L = qGray(Page.pixel(At+QPoint(99,Y))), R = qGray(Page.pixel(At+QPoint(104,Y)));
            for (int X = 100; X < 104; ++X) {
                const int V = (L*(104-X)+R*(X-99)+2)/5;
                Page.setPixel(At+QPoint(X,Y),qRgb(V,V,V));
            }
        }
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        QCOMPARE(Marks.size(),1);
        QCOMPARE(Marks.front().id_,QStringLiteral("logo:뉴토끼#96"));
        const auto Done = RepairMarks(Page,Page.size(),Marks,{});
        QVERIFY(!Done.image_.isNull());
        for (int X = 100; X < 104; ++X) {
            int Bright = 0;
            for (int Y = 24; Y < 120; ++Y)
                Bright += qGray(Done.image_.pixel(At+QPoint(X,Y))) > Tone(X,Y)+20;
            QVERIFY2(Bright < 20,qPrintable(QStringLiteral("%1: %2").arg(X).arg(Bright)));
        }
    }
    void siteInkMargin()
    {
        // 옅은 획도 종이색 추정에서 제외한다. 짙은 획을 메울 때는 번짐까지 덮어야 한다.
        for (const auto& Site : Sites) {
            const auto Shape = QImage::fromData(QByteArray::fromBase64(Site.shape_)).convertToFormat(QImage::Format_Grayscale8);
            QVERIFY(!Shape.isNull());
            for (int Y = 0; Y < Shape.height(); ++Y) {
                const auto* Row = Shape.constScanLine(Y);
                for (int X = 0; X < Shape.width(); ++X) {
                    if (!(Row[X]&1)) continue;
                    for (int J = std::max(0,Y-2); J <= std::min(Y+2,Shape.height()-1); ++J) {
                        const auto* Bits = Shape.constScanLine(J);
                        for (int I = std::max(0,X-2); I <= std::min(X+2,Shape.width()-1); ++I)
                            if (!(Bits[I]&2)) QFAIL(Site.name_);
                    }
                }
            }
        }
    }
    void grayscaleSiteNumber()
    {
        // 720×1025 장의 무채색 338번. 주소의 숫자만 다른 판도 대표 하나를 공유한다.
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Sites[0].pattern_));
        QVERIFY(!Ink.isNull());
        QImage Page(720,1025,QImage::Format_RGB32);
        Page.fill(Qt::white);
        QPainter Pen(&Page);
        Pen.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRect Stamp(0,871,127,152);
        Pen.drawImage(Stamp,Ink);
        const QRect Address(100,985,20,17);
        Pen.fillRect(Address,Qt::white);
        // 글꼴 설치 여부와 관계없이 같은 획을 그린다.
        for (int X : {101,107,113}) {
            for (int Y : {986,992,998}) Pen.fillRect(X,Y,5,2,QColor(201,201,201));
            Pen.fillRect(X+4,986,1,14,QColor(201,201,201));
            if (X == 113) Pen.fillRect(X,986,1,14,QColor(201,201,201));
        }
        Pen.end();
        Page = Page.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGB32);
        const auto Marks = SeekSites(Page,Page.size(),true,{});
        QCOMPARE(Marks.size(),1);
        const auto& M = Marks.front();
        QVERIFY(M.id_.startsWith(QStringLiteral("logo:마나토끼#")));
        QCOMPARE(M.anchor_,4);
        QVERIFY2(QLineF(M.center_,QRectF(Stamp).center()).length() < 3,
                 qPrintable(QStringLiteral("%1 (%2,%3) %4x%5").arg(M.id_).arg(M.center_.x()).arg(M.center_.y())
                            .arg(M.pattern_.width()).arg(M.pattern_.height())));
        const auto Done = RepairMarks(Page,Page.size(),Marks,{});
        QVERIFY(!Done.image_.isNull());
        for (int Y = 986; Y <= 999; ++Y)
            for (int X = 101; X <= 117; ++X) {
                QVERIFY(!InHole(Done,{X,Y}));
                QVERIFY(qGray(Done.image_.pixel(X,Y)) >= 248);
            }
    }
    void siteNumberBackground()
    {
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Sites[0].pattern_));
        QVERIFY(!Ink.isNull());
        for (const bool Crossed : {false,true}) {
            QImage Page(900,1286,QImage::Format_RGB32);
            Page.fill(qRgb(247,247,247));
            QPainter Pen(&Page);
            // 얼굴 뒤는 복잡하지만 두 줄의 주소는 여백에 있다.
            for (int Y = 1096; Y < 1200; Y += 12) Pen.fillRect(4,Y,116,4,Qt::black);
            if (Crossed) Pen.fillRect(126,1210,3,76,Qt::black);
            const auto Pos = (QPointF(Sites[0].x_,Sites[0].y_)-QRectF(Ink.rect()).center()).toPoint();
            Pen.drawImage(Pos,Ink);
            Pen.end();
            const auto Found = SeekSites(Page,Page.size(),true,{});
            QVERIFY(!Found.isEmpty());
            const auto Done = RepairMarks(Page,Page.size(),Found,{});
            QVERIFY(!Done.image_.isNull());
            const QPoint Point(127,1248);
            const int Gray = qGray(Done.image_.pixel(Point));
            if (Crossed) {
                // 칸 선을 여백색으로 덮으면 안 된다.
                QVERIFY(InHole(Done,Point) || Gray < 80);
            } else {
                QVERIFY(!InHole(Done,Point));
                QVERIFY(std::abs(Gray-247) <= 6);
            }
        }
    }
    void coloredSiteStrip()
    {
        // 복잡한 흑백 바탕에는 명암으로 보이지 않던 가는 색 글씨가 남는다.
        for (const int Family : {24,29}) {
            const auto* Strip = std::find_if(std::begin(Sites),std::end(Sites),[&](const SiteData& S) {
                return S.family_ == Family;
            });
            QVERIFY(Strip != std::end(Sites));
            const auto Ink = QImage::fromData(QByteArray::fromBase64(Strip->pattern_));
            QVERIFY(!Ink.isNull());
            QImage Page(Strip->reference_,1286,QImage::Format_RGB32);
            Page.fill(Qt::white);
            const auto Pos = (QPointF(Strip->x_,Strip->y_)-QRectF(Ink.rect()).center()).toPoint();
            QPainter Pen(&Page);
            for (int X = -100; X < Page.width(); X += 6) {
                Pen.setPen(QPen(Qt::black,3));
                Pen.drawLine(X,1180,X+64,1285);
            }
            Pen.drawImage(Pos,Ink);
            Pen.end();
            const auto Marks = SeekSites(Page,Page.size(),true,{});
            const auto Name = QStringLiteral("logo:%1#").arg(QString::fromUtf8(Strip->name_));
            QVERIFY2(std::any_of(Marks.cbegin(),Marks.cend(),[&](const Mark& M) {
                return M.id_.startsWith(Name) && QLineF(M.center_,QRectF(Pos,Ink.size()).center()).length() < 4;
            }),qPrintable(Name));
        }
    }
    void siteRules()
    {
        QImage Page(720,1040,QImage::Format_RGB32);
        Page.fill(qRgb(248,248,248));
        QPainter Pen(&Page);
        Pen.fillRect(0,1002,720,4,Qt::black);
        Pen.fillRect(0,1034,720,6,QColor(40,180,30));
        Pen.fillRect(0,0,6,1040,QColor(40,180,30));
        Pen.end();
        QVERIFY(SeekSites(Page,Page.size(),true,{}).isEmpty());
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
    void narrowSite()
    {
        // 내장 로고와 가로세로 비율이 다르게 찍힌 책이다. 견본을 겹쳐 다듬으면 획이 어긋난 채 굳으므로 배우지 않고 장마다 맞춘다.
        QRect Place;
        QList<MarkSample> Book;
        for (int I = 0; I < 16; ++I) Book.append({I,site::Stamped(I,255,1,&Place,1,.94),site::Size});
        const auto Marks = LearnMarks(Book,{},{});
        for (const auto& M : Marks) QVERIFY2(QLineF(M.center_,QRectF(Place).center()).length() > Place.width()/2,qPrintable(M.id_));
        int Seen = 0;
        for (const auto& S : std::as_const(Book)) Seen += !SeekSites(S.image_,site::Size,true,{}).isEmpty();
        QVERIFY2(Seen >= 10,qPrintable(QString::number(Seen)));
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
    void opaqueDisc()
    {
        // 바깥에는 빗금이 있고 불투명한 원 안에는 없다. 투구 양옆에 남는 회색 원도 함께 채운다.
        const auto& Data = LogoTable[12];
        QImage Page(750,1080,QImage::Format_RGB32);
        Page.fill(Qt::white);
        const double Unit = Data.unit_*Page.width();
        const QPointF At(300,700);
        const auto Center = At+QPointF(Data.discX_+.5,Data.discY_+.5)*Unit;
        QPainter Pen(&Page);
        Pen.setPen(QPen(Qt::black,4));
        for (int X = 100; X < 600; X += 16) Pen.drawLine(X,650,X+140,930);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(37,37,37));
        Pen.drawEllipse(Center,Data.radius_*Unit,Data.radius_*Unit);
        Pen.drawImage(QRectF(At,QSizeF(Data.width_,Data.height_)*Unit),Emblem(Data));
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.items_.size(),1);
        const int Radius = int(Data.radius_*Unit)-4;
        int Seen = 0, Left = 0;
        for (int Y = -Radius; Y < 0; ++Y)
            for (int X = -Radius; X <= Radius; ++X) {
                const auto Point = Center.toPoint()+QPoint(X,Y);
                if (X*X+Y*Y > Radius*Radius || qGray(Page.pixel(Point)) != 37) continue;
                ++Seen;
                if (!InHole(Done,Point) && qGray(Done.image_.pixel(Point)) < 60) ++Left;
            }
        QVERIFY2(Seen > 1000 && Left*10 < Seen,qPrintable(QString("%1 / %2").arg(Left).arg(Seen)));
    }
    void colorLogo_data()
    {
        QTest::addColumn<int>("Site");
        QTest::addColumn<double>("Veil");
        for (int I = 0; I < int(std::size(LogoTable)); ++I) {
            QTest::addRow("%d-%s",I,LogoTable[I].name_) << I << .22;
            if (LogoTable[I].radius_ <= 0) continue;
            QTest::addRow("%d-faint",I) << I << .09;
            QTest::addRow("%d-dark",I) << I << .44;
            if (LogoTable[I].veil_ >= .60) QTest::addRow("%d-dense",I) << I << .60;
        }
    }
    void colorLogo()
    {
        QFETCH(int,Site);
        QFETCH(double,Veil);
        const auto& Data = LogoTable[Site];
        const auto Clean = site::Art(1,255);
        QVERIFY(RepairLogos(Clean,{}).items_.isEmpty());
        const auto Points = qUncompress(QByteArray::fromBase64(Data.probes_));
        const auto Shape = qUncompress(QByteArray::fromBase64(Data.hole_));
        QVERIFY(Points.size() >= 96*6);
        QCOMPARE(Points.size()%6,0);
        QCOMPARE(Shape.size(),((Data.width_+7)/8)*Data.height_);
        for (qsizetype I = 0; I < Points.size(); I += 6) {
            const auto* P = reinterpret_cast<const uchar*>(Points.constData())+I;
            QVERIFY((P[0]|P[1]<<8) < Data.width_);
            QVERIFY((P[2]|P[3]<<8) < Data.height_);
        }
        const double Unit = Data.unit_*Clean.width();
        // 가로로 긴 글씨도 끝까지 그려야 오른쪽 획의 잔여 화소를 검증할 수 있다.
        const QPointF At(std::min(300.,Clean.width()-Data.width_*Unit-12),700);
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
    void logoKeepsInk_data()
    {
        QTest::addColumn<int>("Site");
        QTest::newRow("rabbit") << 0;
        QTest::newRow("peach") << 2;
        QTest::newRow("helmet") << 10;
        QTest::newRow("knight") << 12;
    }
    void logoKeepsInk()
    {
        // 배지 좌우의 숫자와 위쪽 칸 선. 실제로 잉크가 덮인 곳은 비교에서
        // 빼되 반투명 원만 지나간 곳과 그림 바로 옆의 획은 전부 검사한다.
        QFETCH(int,Site);
        const auto& D = LogoTable[Site];
        QImage Art(site::Size,QImage::Format_RGB32);
        Art.fill(Qt::white);
        const double Unit = D.unit_*Art.width();
        const QPointF At(200,400);
        const QPointF Center = At+QPointF(D.discX_+.5,D.discY_+.5)*Unit;
        const double R = D.radius_*Unit;
        QPainter Pen(&Art);
        Pen.setPen(QPen(Qt::black,2));
        for (const int Side : {-1,1}) {
            const QPoint A = (Center+QPointF(Side*(R-6),-13)).toPoint();
            Pen.drawLine(A+QPoint(-10,0),A+QPoint(10,0));
            Pen.drawLine(A+QPoint(10,0),A+QPoint(3,16));
            Pen.drawLine(A+QPoint(-6,4),A+QPoint(-6,16));
        }
        Pen.drawLine(160,398,440,398);
        Pen.end();
        auto Page = Art;
        Pen.begin(&Page);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(0,0,0,56));
        Pen.drawEllipse(Center,R,R);
        Pen.drawImage(QRectF(At,QSizeF(D.width_,D.height_)*Unit),Emblem(D));
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.items_.size(),1);
        int Seen = 0;
        for (int Y = 396; Y <= qRound(Center.y())+6; ++Y)
            for (int X = 150; X <= 450; ++X) {
                if (qGray(Art.pixel(X,Y)) || qGray(Page.pixel(X,Y))) continue;
                ++Seen;
                QVERIFY2(!InHole(Done,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
                QCOMPARE(qGray(Done.image_.pixel(X,Y)),0);
            }
        QVERIFY(Seen > 500);
    }
    void colorLogoOnPattern()
    {
        // 검은 반투명 원만 걸친 보라색 줄무늬는 채우지 않고 되살린다.
        const auto& D = LogoTable[0];
        QImage Clean(site::Size,QImage::Format_RGB32);
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X)
                Clean.setPixel(X,Y,X/16%2 ? qRgb(126,78,151) : qRgb(114,66,139));
        const double Unit = D.unit_*Clean.width();
        const QPointF At(200,400);
        const auto Center = At+QPointF(D.discX_+.5,D.discY_+.5)*Unit;
        const double R = D.radius_*Unit;
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(0,0,0,56));
        Pen.drawEllipse(Center,R,R);
        Pen.drawImage(QRectF(At,QSizeF(D.width_,D.height_)*Unit),Emblem(D));
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.items_.size(),1);
        int Clear = 0, Restored = 0;
        for (int Y = qRound(Center.y()-R); Y <= qRound(Center.y()+R); ++Y)
            for (int X = qRound(Center.x()-R); X <= qRound(Center.x()+R); ++X) {
                if (QLineF(Center,QPointF(X+.5,Y+.5)).length() > R-4 || InHole(Done,{X,Y})) continue;
                ++Clear;
                Restored += std::abs(qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y))) <= 6;
            }
        QVERIFY2(Clear > 100,qPrintable(QString::number(Clear)));
        QVERIFY2(Restored*10 >= Clear*9,qPrintable(QString("%1 / %2").arg(Restored).arg(Clear)));
    }
    void colorLogoUnderText()
    {
        // 실선은 가려서 추론하되 원화에 남긴다. 주소 안의 검은 획은
        // 바깥으로 이어지지 않으므로 새로 채워야 한다.
        const auto& D = LogoTable[0];
        QImage Page(site::Size,QImage::Format_RGB32);
        Page.fill(Qt::white);
        const double Unit = D.unit_*Page.width();
        const QPoint At(200,400);
        const QSize Size(qRound(D.width_*Unit),qRound(D.height_*Unit));
        const int Y = At.y()+Size.height()/3;
        QPainter Pen(&Page);
        Pen.fillRect(At.x()-8,Y,Size.width()+16,3,Qt::black);
        Pen.setRenderHint(QPainter::SmoothPixmapTransform);
        Pen.setOpacity(.45);
        Pen.drawImage(QRect(At,Size),Emblem(D));
        Pen.setOpacity(1);
        const QRect Letter(At.x()+Size.width()/2,At.y()+Size.height()*3/4,3,8);
        Pen.fillRect(Letter,Qt::black);
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.holes_.size(),1);
        const auto& Hole = Done.holes_.first();
        QVERIFY(!Hole.kept_.isNull());
        const auto Kept = [&](QPoint P) {
            const QPoint Local = P-Hole.area_.topLeft();
            return Hole.area_.contains(P) && Hole.kept_.constScanLine(Local.y())[Local.x()];
        };
        int Saved = 0;
        for (int X = At.x(); X < At.x()+Size.width(); ++X)
            Saved += InHole(Done,{X,Y+1}) && Kept({X,Y+1});
        QVERIFY(Saved > 20);
        QVERIFY(InHole(Done,Letter.center()));
        QVERIFY(!Kept(Letter.center()));
    }
    void colorLogoInverse()
    {
        // 바탕을 알고 있는 합성 장. 위는 줄무늬, 주소 아래는 검은 글자다.
        QImage Clean(850,1200,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        const int Top = Clean.height()-LayerHeight;
        QPainter Pen(&Clean);
        for (int X = 0; X < 160; X += 18) Pen.fillRect(X,Top-12,7,110,Qt::black);
        // 이 시험은 GUI 없이 실행하므로 글꼴 없이 H와 C를 그린다.
        Pen.fillRect(13,Top+108,4,24,Qt::black);
        Pen.fillRect(29,Top+108,4,24,Qt::black);
        Pen.fillRect(13,Top+118,20,4,Qt::black);
        Pen.fillRect(42,Top+108,4,24,Qt::black);
        Pen.fillRect(42,Top+108,19,4,Qt::black);
        Pen.fillRect(42,Top+128,19,4,Qt::black);
        Pen.end();

        const auto& Film = LogoLayers[std::size(LogoLayers)-1];
        const auto Bytes = qUncompress(QByteArray::fromBase64(Film.pixels_));
        QCOMPARE(Bytes.size(),LayerWidth*LayerHeight*4);
        auto Page = Clean;
        int Printed = 0, Ink = 0;
        for (int Y = 0; Y < LayerHeight; ++Y)
            for (int X = 0; X < LayerWidth; ++X) {
                const auto* C = reinterpret_cast<const uchar*>(Bytes.constData())+4*(Y*LayerWidth+X);
                if (!C[3]) continue;
                const int Gray = qGray(Clean.pixel(X,Y+Top));
                const int Base = qRound(Gray*(1-C[3]/255.));
                Page.setPixel(X,Y+Top,qRgb(C[0]+Base,C[1]+Base,C[2]+Base));
                Printed += C[3] == 117;
                Ink += Y >= 98 && Gray < 32;
            }
        QVERIFY(Printed > 8000 && Ink > 50);
        const auto Done = RepairLogos(Page,{});
        QCOMPARE(Done.items_.size(),1);
        QCOMPARE(Done.items_.first().state_,MarkRepair::State::Restored);
        QVERIFY(Done.holes_.isEmpty());
        QCOMPARE(Done.painted_.size(),1);
        int Error = 0;
        for (int Y = Top; Y < Page.height(); ++Y)
            for (int X = 0; X < LayerWidth; ++X)
                Error += std::abs(qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y)));
        QVERIFY2(Error < Printed,qPrintable(QString::number(Error)));
    }
    void clippedLogo()
    {
        // 옆 두 줄 판의 그림만 장 끝에 걸리면 본문으로 본다.
        const auto& Data = LogoTable[7];
        auto Page = site::Art(1,255);
        const auto Size = QSizeF(Data.width_,Data.height_)*(Data.unit_*Page.width());
        QPainter Pen(&Page);
        Pen.setRenderHint(QPainter::SmoothPixmapTransform);
        Pen.drawImage(QRectF(QPointF(Page.width()-.4*Size.width(),700),Size),Emblem(Data));
        Pen.end();
        const auto Done = RepairLogos(Page,{});
        QVERIFY(Done.items_.isEmpty());
        QVERIFY(Done.image_.isNull());
    }
    void blankLogo_data()
    {
        QTest::addColumn<int>("Site");
        QTest::addColumn<int>("Paper");
        QTest::addColumn<int>("Scene"); // 0 빈 종이, 1 로고를 지나는 선, 2 두 색으로 갈린 종이
        for (int I = 0; I < int(std::size(LogoTable)); ++I) {
            QTest::addRow("white-%d",I) << I << 255 << 0;
            QTest::addRow("black-%d",I) << I << 0 << 0;
        }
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
        const QPointF At(std::min(300.,Page.width()-Data.width_*Unit-12),700);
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
    // 화소 사이에 놓이고 크기와 짙기도 조금 다른 내장 로고. 견본을 화소 격자에 맞춰 빼면 윤곽이 그대로 남는다.
    static QImage Shifted(const QImage& Page, const Mark& M, QPointF At, double Size, double Depth)
    {
        auto Marked = Page;
        QPainter Pen(&Marked);
        Pen.setRenderHint(QPainter::SmoothPixmapTransform);
        Pen.drawImage(QRectF(At,QSizeF(M.pattern_.size())*Size),M.pattern_);
        Pen.end();
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                const auto A = Page.pixel(X,Y), B = Marked.pixel(X,Y);
                if (A == B) continue;
                const auto Mix = [&](int From, int To) { return std::clamp(qRound(From+(To-From)*Depth),0,255); };
                Marked.setPixel(X,Y,qRgb(Mix(qRed(A),qRed(B)),Mix(qGreen(A),qGreen(B)),Mix(qBlue(A),qBlue(B))));
            }
        return Marked;
    }
    // 고르고 옅은 원판과 짙은 글자로 된 표식. 여러 장에서 배운 것이 아니라 한 장에서 알아본 내장 로고처럼 쓴다.
    static Mark Faint()
    {
        auto M = Model(Badge);
        M.samples_ = M.pages_ = 1;
        return M;
    }
    void betweenPixels_data()
    {
        QTest::addColumn<QColor>("Paper");
        QTest::addColumn<double>("Depth");
        QTest::newRow("white") << QColor(255,255,255) << 1.;
        QTest::newRow("deep") << QColor(255,255,255) << 1.3;
        QTest::newRow("beige") << QColor(228,214,190) << 1.15;
        QTest::newRow("dark") << QColor(52,40,46) << 1.;
    }
    void betweenPixels()
    {
        // 한 화소의 몇 분의 일만 비껴 찍혀도 지운 자리에 밝고 어두운 윤곽이 나란히 남는다. 둘 다 자국이다.
        QFETCH(QColor,Paper);
        QFETCH(double,Depth);
        const auto M = Faint();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Paper);
        QPainter Pen(&Clean);
        Pen.setPen(QPen(Qt::black,3));
        Pen.drawLine(20,40,460,70);
        Pen.drawLine(140,250,360,390);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152.45,278.4},1.008,Depth);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Dark = 0, Light = 0, Line = 0;
        for (int Y = 270; Y < 365; ++Y)
            for (int X = 145; X < 335; ++X) {
                const int D = qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y));
                // 비스듬한 칸 선은 남고, 그 둘레의 흐린 화소는 재지 않는다.
                const double Away = std::abs((Y-250)*220-(X-140)*140)/260.8;
                if (Away < 1) Line = std::max(Line,qGray(Done.image_.pixel(X,Y)));
                if (Away < 6 || InHole(Done,{X,Y})) continue;
                Dark = std::max(Dark,-D);
                Light = std::max(Light,D);
            }
        QVERIFY2(Dark <= 8 && Light <= 8,qPrintable(QString("dark %1 light %2").arg(Dark).arg(Light)));
        QVERIFY2(Line < 90,qPrintable(QString::number(Line)));
    }
    void colorLineUnderGrayMark()
    {
        // 잿빛 표식은 원화를 물들이지 않는다. 표식 안에서 시작하고 끝나는 색 선도 색을 지킨다.
        const auto M = Faint();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.fillRect(205,290,60,4,QColor(150,90,180));
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        for (int X = 208; X < 262; ++X) {
            const auto C = Done.image_.pixel(X,291);
            QVERIFY2(!InHole(Done,{X,291}) && qBlue(C)-qGreen(C) > 60,qPrintable(QString("%1: %2 %3 %4").arg(X).arg(qRed(C)).arg(qGreen(C)).arg(qBlue(C))));
        }
    }
    void texturedGround()
    {
        // 천이나 물감의 잔무늬를 고른 바탕으로 보고 한 색으로 덮으면 안 된다.
        const auto M = Faint();
        QImage Clean(M.page_,QImage::Format_RGB32);
        uint Seed = 7;
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X) {
                Seed = Seed*1664525u+1013904223u;
                const int V = 70+int(Seed>>24)%13;
                Clean.setPixel(X,Y,qRgb(V,V-12,V-20));
            }
        const auto Page = Shifted(Clean,M,{152,278},1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        double Before = 0, After = 0;
        int Count = 0;
        for (int Y = 285; Y < 350; ++Y)
            for (int X = 200; X < 278; ++X) {
                if (InHole(Done,{X,Y})) continue;
                Before += std::pow(qGray(Clean.pixel(X,Y))-67.,2);
                After += std::pow(qGray(Done.image_.pixel(X,Y))-67.,2);
                ++Count;
            }
        QVERIFY(Count > 2500);
        QVERIFY2(After > .6*Before,qPrintable(QString("%1 -> %2").arg(Before/Count).arg(After/Count)));
    }
    void visibleOutline()
    {
        // 남은 윤곽은 바탕보다 어둡든 밝든 찾아낸다. 깨끗하면 아무것도 찾지 않는다.
        const auto M = Faint();
        const QRect Window(0,0,220,120);
        const auto Ink = detail::Place(M.pattern_,QRectF(20,20,174,78),Window);
        const auto Skip = detail::Plane(Window.size());
        for (const int Left : {0,14,-14}) {
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            Page.fill(QColor(200,200,200));
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X)
                    if (Ink.data_[size_t(Y)*Page.width()+X][0] > .3f) {
                        const int V = 200-Left;
                        Page.setPixel(X,Y,qRgb(V,V,V));
                    }
            auto Art = detail::Plane(Window.size());
            QCOMPARE(detail::Visible(Page,Ink,Skip,Art,{}).isNull(),Left == 0);
            // 옅은 자국은 둘레의 바탕색으로 덮인다.
            detail::Flatten(Page,Ink,Skip,{});
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X)
                    QVERIFY2(std::abs(qGray(Page.pixel(X,Y))-200) <= 1,qPrintable(QString("%1: %2,%3 = %4").arg(Left).arg(X).arg(Y).arg(qGray(Page.pixel(X,Y)))));
        }
    }
    void firmArt()
    {
        // 어두운 표지의 흰 글자는 로고에 걸쳐 있어도 구멍에 넣지 않는다.
        const auto M = Faint();
        const QRect Window(0,0,220,120);
        const auto Ink = detail::Place(M.pattern_,QRectF(20,20,174,78),Window);
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(QColor(60,46,50));
        QPainter Pen(&Page);
        for (int I = 0; I < 6; ++I) Pen.fillRect(30+I*28,52,4,22,Qt::white);
        Pen.end();
        const auto Art = detail::Firm(Page,Ink,detail::Plane(Window.size()),{});
        for (int I = 0; I < 6; ++I)
            for (int Y = 53; Y < 73; ++Y) QVERIFY(Art.constScanLine(Y)[31+I*28]);
        QVERIFY(!Art.constScanLine(30)[110] && !Art.constScanLine(90)[60]);
    }
    void borrowedMark()
    {
        // 앞 화에서 배운 표식이 이 화에서는 더 크게 찍혔다. 내장 견본이 조금 다르면 배운 것을 늘려 쓴다.
        auto Learned = Faint();
        Learned.id_ = QStringLiteral("logo:learned");
        Learned.samples_ = Learned.pages_ = 16;
        const double Size = 1.18;
        QImage Clean(Learned.page_,QImage::Format_RGB32);
        Clean.fill(QColor(236,236,236));
        const auto Page = Shifted(Clean,Learned,{120.3,270.6},Size,1);
        auto Site = Faint();
        Site.id_ = QStringLiteral("logo:site");
        Site.pattern_ = Site.pattern_.scaled(Site.pattern_.size()*Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
            .scaled(Site.pattern_.size()*.6,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
            .scaled(Site.pattern_.size()*Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        Site.mask_ = Site.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        Site.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        Site.hole_ = Site.mask_;
        Site.center_ = QPointF(120,270)+QRectF(Site.pattern_.rect()).center();
        const auto Best = BorrowMark(Page,Page.size(),{Learned},Site,{});
        QCOMPARE(Best.id_,Learned.id_);
        QCOMPARE(Best.samples_,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{Best},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        for (int Y = 260; Y < 375; ++Y)
            for (int X = 110; X < 335; ++X)
                QVERIFY2(InHole(Done,{X,Y}) || std::abs(qGray(Done.image_.pixel(X,Y))-236) <= 6,qPrintable(QString("%1,%2").arg(X).arg(Y)));
        // 다른 모양을 배웠으면 내장 견본을 그대로 쓴다.
        auto Other = Model(Strip);
        Other.samples_ = Other.pages_ = 16;
        QCOMPARE(BorrowMark(Page,Page.size(),{Other},Site,{}).id_,Site.id_);
    }
    void movedMark()
    {
        // 화 중간에 로고가 다른 구석으로 옮겨 찍혀도 배운 표식을 장 전체에서 찾는다. 표식이 없는 장에서는 찾지 않는다.
        auto Learned = Faint();
        Learned.id_ = QStringLiteral("logo:learned");
        Learned.samples_ = Learned.pages_ = 16;
        QImage Clean(Learned.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.setPen(QPen(Qt::black,2));
        for (int I = 0; I < 12; ++I) Pen.drawLine(10,30+I*47,470,10+I*52);
        Pen.end();
        QVERIFY(RoamMarks(Clean,Clean.size(),{Learned},{}).isEmpty());
        const auto Page = Shifted(Clean,Learned,{31.4,60.3},1,1);
        const auto Found = RoamMarks(Page,Page.size(),{Learned},{});
        QCOMPARE(Found.size(),1);
        const auto Center = QPointF(31.4,60.3)+QRectF(Learned.pattern_.rect()).center();
        const auto Away = Found.first().center_-Center;
        QVERIFY2(std::hypot(Away.x(),Away.y()) < 1.5,qPrintable(QString("%1,%2").arg(Away.x()).arg(Away.y())));
        // 한두 장에서만 본 표식으로는 장 전체를 훑지 않는다.
        Learned.samples_ = Learned.pages_ = 2;
        QVERIFY(RoamMarks(Page,Page.size(),{Learned},{}).isEmpty());
    }
    // 불투명도 .5 의 흰 띠 위에 짙은 막대로 쓴 글자. Kind 마다 막대의 배열이 다르다.
    static QImage Glyphs(QSize Size, int Kind, QColor Ink = QColor(70,70,70,128))
    {
        QImage Out(Size,QImage::Format_RGBA8888);
        Out.fill(QColor(255,255,255,Ink.alpha()));
        QPainter Pen(&Out);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        uint Seed = 11+Kind*977;
        for (int Y = 3; Y+12 < Size.height(); Y += 16)
            for (int X = 3; X+9 < Size.width(); X += 11) {
                Seed = Seed*1664525u+1013904223u;
                const int Bars = Seed>>28;
                if (Bars & 1) Pen.fillRect(X,Y,8,3,Ink);
                if (Bars & 2) Pen.fillRect(X,Y+9,8,3,Ink);
                if (Bars & 4) Pen.fillRect(X,Y,3,12,Ink);
                if (Bars & 8 || !Bars) Pen.fillRect(X+5,Y,3,12,Ink);
            }
        Pen.end();
        return Out;
    }
    void wrongNumber()
    {
        // 앞 화에서 배운 번호로 이 화의 번호를 빼면 없는 획이 거꾸로 찍힌다. 망점 위에서도 그 글자 칸을 알아본다.
        const QRect Window(0,0,180,90);
        const QRectF Area(20,20,140,50);
        const auto Ink = detail::Place(Glyphs({140,50},1),Area,Window);
        for (const int Kind : {1,2}) {
            const auto Real = detail::Place(Glyphs({140,50},Kind),Area,Window);
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X) {
                    const auto J = size_t(Y)*Page.width()+X;
                    const double Base = (X+Y)%4 && (X-Y+200)%4 ? 205 : 150;
                    const double V = (Base*(1-Real.data_[J][0])+Real.data_[J][1]-Ink.data_[J][1])/(1-Ink.data_[J][0]);
                    const int G = std::clamp(int(std::lround(V)),0,255);
                    Page.setPixel(X,Y,qRgb(G,G,G));
                }
            const auto Wrong = detail::Misfit(Page,Ink,detail::Plane(Window.size()),{});
            if (Kind == 1) { QVERIFY(Wrong.isNull()); continue; }
            QVERIFY(!Wrong.isNull());
            int Marked = 0;
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X) {
                    if (!Wrong.constScanLine(Y)[X]) continue;
                    ++Marked;
                    QVERIFY(Area.adjusted(-1,-1,1,1).contains(X,Y));
                }
            QVERIFY2(Marked > 140*50/4,qPrintable(QString::number(Marked)));
        }
    }
    void missingDisc()
    {
        // 글자만 있는 견본으로 원판까지 있는 판을 지우면 옅은 원판이 통째로 남는다. 표식 상자에 갇힌 것만 지운다.
        const QRect Window(0,0,220,140);
        QImage Pattern(180,100,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Pen(&Pattern);
        Pen.fillRect(80,0,20,66,QColor(120,120,120,90));
        Pen.drawImage(0,66,Glyphs({180,34},1,QColor(90,90,90,110)));
        Pen.end();
        const auto Ink = detail::Place(Pattern,QRectF(20,20,180,100),Window);
        const auto Skip = detail::Plane(Window.size());
        const auto Draw = [&](bool Band, bool Blots = false) {
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            Page.fill(Qt::white);
            QPainter Brush(&Page);
            Brush.setPen(Qt::NoPen);
            Brush.setBrush(Blots ? QColor(238,238,238) : QColor(242,242,242));
            if (Band) Brush.drawRect(0,44,220,12);
            else if (Blots) for (int I = 0; I < 21; ++I) Brush.drawRect(24+I%7*25,24+I/7*20,14,12);
            else Brush.drawEllipse(QPointF(110,58),36,36);
            Brush.fillRect(50,60,16,3,QColor(120,200,130));
            return Page;
        };
        auto Page = Draw(false);
        detail::Flatten(Page,Ink,Skip,{});
        QCOMPARE(qGray(Page.pixel(86,50)),242);
        Page = Draw(false);
        detail::Flatten(Page,Ink,Skip,{},true);
        for (int Y = 24; Y < 84; ++Y)
            for (int X = 70; X < 150; ++X)
                QVERIFY2(qGray(Page.pixel(X,Y)) >= 253,qPrintable(QString("%1,%2 = %3").arg(X).arg(Y).arg(qGray(Page.pixel(X,Y)))));
        // 로고 안에서 끝나는 짧은 색 선은 원화다.
        QVERIFY(qGreen(Page.pixel(58,61))-qRed(Page.pixel(58,61)) > 50);
        // 칸에서 두 번째로 흔한 밝기라도 상자 밖에 없으면 남은 자국이다.
        Page = Draw(false,true);
        detail::Flatten(Page,Ink,Skip,{},true);
        for (int I = 0; I < 14; ++I) QVERIFY2(qGray(Page.pixel(30+I%7*25,29+I/7*20)) >= 253,qPrintable(QString::number(I)));
        // 상자 밖으로 이어지는 옅은 띠도 원화의 명암이다.
        Page = Draw(true);
        detail::Flatten(Page,Ink,Skip,{},true);
        QCOMPARE(qGray(Page.pixel(60,50)),242);
        QCOMPARE(qGray(Page.pixel(160,50)),242);
    }
    void strayDot()
    {
        // 주소의 마침표는 견본에서 빠지기 쉽다. 획 곁의 옅은 점은 지우고, 대사의 마침표처럼 짙은 점은 남긴다.
        const QRect Window(0,0,200,90);
        QImage Pattern(134,50,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Brush(&Pattern);
        for (int X = 0; X < Pattern.width(); X += 10) Brush.fillRect(X,0,4,50,QColor(120,120,120,77));
        Brush.end();
        const auto Ink = detail::Place(Pattern,QRectF(20,20,134,50),Window);
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(Qt::white);
        QPainter Pen(&Page);
        Pen.fillRect(160,40,2,2,QColor(205,205,205));
        Pen.fillRect(160,56,2,2,QColor(20,20,20));
        Pen.end();
        detail::Flatten(Page,Ink,detail::Plane(Window.size()),{});
        QVERIFY2(qGray(Page.pixel(160,40)) >= 254,qPrintable(QString::number(qGray(Page.pixel(160,40)))));
        QCOMPARE(qGray(Page.pixel(161,57)),20);
    }
    void thinRim()
    {
        // 원판의 폭이 한 화소 어긋나면 가는 테두리만 남는다. 줄의 양쪽 경사가 서로 지워져도 찾아내고, 줄 자체를 돌려준다.
        const QRect Window(0,0,160,160);
        QImage Pattern(100,100,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Pen(&Pattern);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(150,150,150,80));
        Pen.drawEllipse(QRectF(1,1,98,98));
        Pen.end();
        const auto Ink = detail::Place(Pattern,QRectF(30,30,100,100),Window);
        const auto Skip = detail::Plane(Window.size());
        for (const int Left : {0,24,-24}) {
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            Page.fill(QColor(120,120,120));
            if (Left) {
                QPainter Brush(&Page);
                Brush.setRenderHint(QPainter::Antialiasing);
                Brush.setPen(QPen(QColor(120+Left,120+Left,120+Left),1.2));
                Brush.drawEllipse(QRectF(31,31,98,98));
            }
            auto Art = detail::Plane(Window.size());
            const auto Seen = detail::Visible(Page,Ink,Skip,Art,{});
            QCOMPARE(Seen.isNull(),Left == 0);
            if (!Left) continue;
            int Thin = 0;
            for (int Y = 0; Y < Seen.height(); ++Y)
                for (int X = 0; X < Seen.width(); ++X) Thin += Seen.constScanLine(Y)[X] == 255;
            QVERIFY2(Thin > 150,qPrintable(QString::number(Thin)));
        }
    }
    void outlineSeam()
    {
        // 질감이 있는 바탕에서 원판의 윤곽을 따라 남은 한 화소 너비의 선은 지우고, 윤곽을 가로지르는 원화의 선은 남긴다.
        const QRect Window(0,0,160,160);
        QImage Pattern(100,100,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Pen(&Pattern);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(150,150,150,100));
        Pen.drawEllipse(QRectF(1,1,98,98));
        Pen.end();
        const auto Ink = detail::Place(Pattern,QRectF(30,30,100,100),Window);
        const auto Rim = [](int X, int Y) { return std::hypot(X-79.5,Y-79.5); };
        for (const int Left : {60,22}) {
            QImage Clean(Window.size(),QImage::Format_RGBA8888);
            uint Seed = 3;
            for (int Y = 0; Y < 160; ++Y)
                for (int X = 0; X < 160; ++X) {
                    const auto Next = [&] { Seed = Seed*1664525u+1013904223u; return int(Seed>>24)%33-16; };
                    const int R = 150+Next(), G = 90+Next(), B = 70+Next();
                    Clean.setPixel(X,Y,X >= 100 && X <= 102 ? qRgb(10,10,10) : qRgb(R,G,B));
                }
            auto Page = Clean.copy();
            for (int Y = 0; Y < 160; ++Y)
                for (int X = 0; X < 160; ++X)
                    if (std::abs(Rim(X,Y)-49) < .5 && (X < 100 || X > 102)) {
                        const auto C = Clean.pixel(X,Y);
                        Page.setPixel(X,Y,qRgb(qRed(C)+Left,qGreen(C)+Left,qBlue(C)+Left));
                    }
            const auto Over = [&](const QImage& Image) {
                double Sum = 0;
                int Count = 0;
                for (int Y = 0; Y < 160; ++Y)
                    for (int X = 0; X < 160; ++X)
                        if (std::abs(Rim(X,Y)-49) < .5 && std::abs(X-101) > 3) { Sum += qGreen(Image.pixel(X,Y))-90.; ++Count; }
                return Sum/Count;
            };
            detail::Seam(Page,Ink,detail::Plane(Window.size()),{});
            QVERIFY2(std::abs(Over(Page)) < .35*Left,qPrintable(QString("%1: %2").arg(Left).arg(Over(Page))));
            for (int Y = 0; Y < 160; ++Y)
                for (int X = 0; X < 160; ++X)
                    if (X == 101 || std::abs(Rim(X,Y)-49) > 4) QCOMPARE(Page.pixel(X,Y),Clean.pixel(X,Y));
        }
    }
    void artAlongOutline()
    {
        // 검은 바탕의 흰 띠가 옅은 원판의 윤곽과 나란히 스친다. 옅은 표식이 어긋나 생길 수 있는 차이보다 크므로 원화의 경계로 보고 그대로 둔다.
        const QRect Window(0,0,160,160);
        QImage Pattern(100,100,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Pen(&Pattern);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(90,90,90,80));
        Pen.drawEllipse(QRectF(1,1,98,98));
        Pen.end();
        const auto Ink = detail::Place(Pattern,QRectF(30,30,100,100),Window);
        for (int Edge = 27; Edge <= 35; ++Edge)
            for (const int Wide : {5,8,14}) {
                QImage Page(Window.size(),QImage::Format_RGBA8888);
                Page.fill(Qt::black);
                QPainter Strip(&Page);
                Strip.setRenderHint(QPainter::Antialiasing);
                Strip.translate(Edge,80);
                Strip.rotate(4);
                Strip.fillRect(QRectF(-Wide,-120,Wide,240),Qt::white);
                Strip.end();
                const auto Clean = Page.copy();
                detail::Seam(Page,Ink,detail::Plane(Window.size()),{});
                for (int Y = 0; Y < 160; ++Y)
                    for (int X = 0; X < 160; ++X)
                        QVERIFY2(std::abs(qGray(Page.pixel(X,Y))-qGray(Clean.pixel(X,Y))) < 60,qPrintable(QString("%1 %2: %3,%4").arg(Edge).arg(Wide).arg(X).arg(Y)));
            }
    }
    // 실제로 다시 그려지는 화소. 모형에게만 가리고 원화를 남기는 획은 빼고 본다.
    static bool Redrawn(const MarkRepair& R, QPoint P)
    {
        for (const auto& Hole : R.holes_) {
            const auto At = P-Hole.area_.topLeft();
            if (Hole.area_.contains(P) && Hole.mask_.constScanLine(At.y())[At.x()] && (Hole.kept_.isNull() || !Hole.kept_.constScanLine(At.y())[At.x()])) return true;
        }
        return false;
    }
    void letterUnderOtherPlate()
    {
        // 견본보다 훨씬 진한 판은 역함수로 풀지 않고 통째로 다시 그린다. 그 밑의 대사는 남기고, 로고의 획이 토막 낸 칸 선은
        // 조각을 남기지 않고 모형이 잇게 한다.
        auto M = Faint();
        M.source_ = std::make_shared<Mark>(Faint());
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        for (int I = 0; I < 4; ++I) {
            Pen.fillRect(200+I*24,284,3,14,Qt::black);
            Pen.fillRect(200+I*24,289,11,3,Qt::black);
        }
        Pen.fillRect(120,340,240,2,Qt::black);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,2.2);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.holes_.isEmpty());
        const auto Shown = Done.image_.isNull() ? Page : Done.image_;
        int Left = 0, Veiled = 0;
        for (int Y = 279; Y < 354; ++Y)
            for (int X = 153; X < 324; ++X) {
                const bool Black = qGray(Clean.pixel(X,Y)) < 20, Hole = Redrawn(Done,{X,Y});
                if (Y == 340 || Y == 341) { QCOMPARE(Hole,InHole(Done,{X,Y})); continue; }
                if (Black) QVERIFY2(!Hole && qGray(Shown.pixel(X,Y)) < 60,qPrintable(QString("%1,%2").arg(X).arg(Y)));
                else Left += !Hole && qGray(Shown.pixel(X,Y)) < 215;
                Veiled += Black && InHole(Done,{X,Y});
            }
        // 남긴 획도 모형에게는 가린다. 토막 난 획을 보여 주면 모형이 무늬를 지어낸다.
        QVERIFY2(Veiled > 200,qPrintable(QString::number(Veiled)));
        // 글자 바로 곁의 화소만 남는다.
        QVERIFY2(Left < 420,qPrintable(QString::number(Left)));
    }
    void fullStopUnderPlate()
    {
        // 글자 뒤의 마침표는 글자보다 훨씬 작고 제 크기보다 멀리 떨어져 있다. 곁에 글자가 없는 같은 크기의 얼룩은 지키지 않는다.
        auto M = Faint();
        M.source_ = std::make_shared<Mark>(Faint());
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.fillRect(200,284,4,18,Qt::black);
        Pen.fillRect(200,291,14,4,Qt::black);
        const QRect Stop(233,294,8,8), Alone(290,330,8,8);
        Pen.fillRect(Stop,Qt::black);
        Pen.fillRect(Alone,Qt::black);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,2.2);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(InHole(Done,Stop.center()) && InHole(Done,Alone.center()));
        QVERIFY(!Redrawn(Done,Stop.center()) && !Redrawn(Done,{202,300}));
        QVERIFY(Redrawn(Done,Alone.center()));
    }
    void hairlightOnBlackPage()
    {
        // 검은 장에 진하게 찍힌 로고의 밝은 획도 흰 글자처럼 보인다. 견본의 획 위에 있으면 남기지 않고, 그 밖의 흰 글자는 남긴다.
        auto M = Faint();
        // 검은 바탕에서 밝게 드러나는 획
        for (int Y = 0; Y < M.pattern_.height(); ++Y)
            for (int X = 0; X < M.pattern_.width(); ++X) {
                auto* P = M.pattern_.scanLine(Y)+4*X;
                if (P[3] > 40) P[0] = P[1] = P[2] = 250;
            }
        M.source_ = std::make_shared<Mark>(M);
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::black);
        QPainter Pen(&Clean);
        for (int I = 0; I < 3; ++I) {
            Pen.fillRect(212+I*20,284,3,12,Qt::white);
            Pen.fillRect(212+I*20,289,10,3,Qt::white);
        }
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,3.1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.holes_.isEmpty());
        int Kept = 0;
        for (int Y = 279; Y < 354; ++Y)
            for (int X = 153; X < 324; ++X) {
                if (qGray(Clean.pixel(X,Y)) > 200) QVERIFY2(!Redrawn(Done,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
                else if (Y > 300) Kept += InHole(Done,{X,Y}) && !Redrawn(Done,{X,Y});
            }
        QCOMPARE(Kept,0);
    }
    void unbrokenLineUnderPlate()
    {
        // 로고에 끊기지 않고 구멍을 가로지르는 선은 그대로 두고 모형에게도 보여 준다. 다시 그리면 말풍선의 테두리가 끊긴다.
        auto M = Faint();
        M.source_ = std::make_shared<Mark>(Faint());
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.fillRect(120,289,240,3,Qt::black);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,2.2);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.holes_.isEmpty());
        const auto Shown = Done.image_.isNull() ? Page : Done.image_;
        for (int Y = 289; Y < 292; ++Y)
            for (int X = 122; X < 358; ++X)
                QVERIFY2(!InHole(Done,{X,Y}) && qGray(Shown.pixel(X,Y)) < 60,qPrintable(QString("%1,%2").arg(X).arg(Y)));
        QVERIFY(Redrawn(Done,{240,310}) || qGray(Shown.pixel(240,310)) > 200);
    }
    void artUnderOtherPlate()
    {
        // 견본보다 진한 판이라도 밑에 그림이 많거나 색이 있는 장은 통째로 다시 그리지 않는다. 그림이 적은 흑백 장에서만 다시 그린다.
        // 두 배쯤 진해 획이 그대로 읽히는 판은 색이 있어도 다시 그리지만, 밑에 짙은 획이 많으면 그 그림을 지키려고 그대로 둔다.
        for (const double Depth : {1.46,2.}) for (const int Kind : {0,1,2}) {
            auto M = Faint();
            M.source_ = std::make_shared<Mark>(Faint());
            M.frame_ = QRectF(M.pattern_.rect());
            M.fitted_ = QRectF(152,278,174,78);
            QImage Clean(M.page_,QImage::Format_RGB32);
            Clean.fill(Kind == 2 ? QColor(150,190,235) : QColor(Qt::white));
            QPainter Pen(&Clean);
            for (int I = 0; Kind == 1 && I < 24; ++I) Pen.fillRect(140+I*9,270,4,100,Qt::black);
            Pen.end();
            auto Other = M;
            for (int Y = 0; Y < Other.pattern_.height(); ++Y)
                for (int X = 0; X < Other.pattern_.width(); ++X) {
                    auto& A = Other.pattern_.scanLine(Y)[4*X+3];
                    A = uchar(std::min(255.,A*Depth));
                }
            const auto Page = Shifted(Clean,Other,{152,278},1,1);
            const auto Done = RepairMarks(Page,Page.size(),{M},{});
            QCOMPARE(Done.items_.size(),1);
            QVERIFY2((Done.items_.first().state_ == MarkRepair::State::Covered) == (Kind == 0 || (Depth > 1.5 && Kind == 2)),
                qPrintable(QString("%1 %2: %3 %4").arg(Depth).arg(Kind).arg(int(Done.items_.first().state_)).arg(Done.items_.first().residual_)));
        }
    }
    static Mark Banner()
    {
        // 한 줄로 긴 주소와 가운데의 속이 찬 그림. 글자 사이까지 판을 통째로 뺀다.
        Mark M;
        M.id_ = QStringLiteral("banner");
        M.page_ = {480,640};
        M.pattern_ = QImage(300,40,QImage::Format_RGBA8888);
        M.pattern_.fill(Qt::transparent);
        QPainter Pen(&M.pattern_);
        for (int X = 4; X < 290; X += 16) {
            Pen.fillRect(X,3,4,34,QColor(40,40,40));
            Pen.fillRect(X+4,3,5,4,QColor(40,40,40));
        }
        Pen.fillRect(124,3,52,34,QColor(40,40,40));
        Pen.end();
        M.mask_ = QImage(M.pattern_.size(),QImage::Format_Grayscale8);
        M.mask_.fill(255);
        M.hole_ = M.mask_;
        M.center_ = {240,412};
        M.solid_ = true;
        M.kind_ = Mark::Kind::Opaque;
        return M;
    }
    void plateOnBlankPaper()
    {
        // 흰 종이에 찍힌 짙은 주소. 둘레가 빈 종이면 모형에 맡기지 않고 종이색으로 메운다. 모형은 거기에 없던 결을 그린다.
        const auto M = Banner();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(QColor(250,248,244));
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.drawImage(90,392,M.pattern_);
        Pen.end();
        const auto R = RepairMarks(Page,{},RecognizeMarks({0,Page,Page.size()},{M},{}),{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(R.items_.first().state_,MarkRepair::State::Covered);
        QVERIFY(R.holes_.isEmpty());
        QCOMPARE(Traces(R,Page,Clean,3),0);
    }
    void plateAcrossDrawing()
    {
        // 가운데에만 칸선이 지난다. 선이 지나는 토막은 위에서 아래까지 모형에 맡기고 나머지 빈 종이만 메운다.
        const auto M = Banner();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Draw(&Clean);
        Draw.fillRect(240,340,2,140,Qt::black);
        Draw.end();
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.drawImage(90,392,M.pattern_);
        Pen.end();
        const auto R = RepairMarks(Page,{},RecognizeMarks({0,Page,Page.size()},{M},{}),{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(Traces(R,Page,Clean),0);
        // 선은 한 화소도 종이색으로 덮지 않는다.
        for (int Y = 392; Y < 432; ++Y) QVERIFY2(InHole(R,{240,Y}),qPrintable(QString::number(Y)));
        for (int X = 90; X < 390; ++X) if (X < 190 || X > 290) QVERIFY2(!InHole(R,{X,412}),qPrintable(QString::number(X)));
    }
    void lineBehindDisc()
    {
        // 속이 찬 원판 밑으로 선이 지나면 획 사이로도 판의 둘레로도 드러나지 않는다. 견본보다 어두운 화소로 알아보고 종이색으로 덮지 않는다.
        auto M = Banner();
        M.pattern_ = QImage(60,60,QImage::Format_RGBA8888);
        M.pattern_.fill(Qt::transparent);
        QPainter Pen(&M.pattern_);
        Pen.fillRect(4,4,52,52,QColor(160,160,160));
        Pen.end();
        M.mask_ = QImage(M.pattern_.size(),QImage::Format_Grayscale8);
        M.mask_.fill(255);
        M.hole_ = M.mask_;
        const QPoint At(210,382);
        for (const bool Line : {true,false}) {
            QImage Page(M.page_,QImage::Format_RGB32);
            Page.fill(Qt::white);
            QPainter Draw(&Page);
            Draw.drawImage(At,M.pattern_);
            if (Line) Draw.fillRect(238,388,3,48,Qt::black);
            Draw.end();
            const auto R = RepairMarks(Page,{},{M},{});
            QCOMPARE(R.items_.size(),1);
            for (int Y = 392; Y < 432; ++Y) QCOMPARE(InHole(R,{239,Y}),Line);
        }
    }
    void lineAlongPlate()
    {
        // 바닥선이 주소 밑을 따라 길게 지난다. 판의 둘레에는 드러나지 않고 글자 사이로만 보인다.
        const auto M = Banner();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Draw(&Clean);
        Draw.fillRect(40,414,400,2,QColor(60,60,60));
        Draw.end();
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.drawImage(90,392,M.pattern_);
        Pen.end();
        const auto R = RepairMarks(Page,{},RecognizeMarks({0,Page,Page.size()},{M},{}),{});
        QCOMPARE(R.items_.size(),1);
        QCOMPARE(Traces(R,Page,Clean),0);
    }
    void thinLinesUnderOtherPlate()
    {
        // 옅은 선 몇 줄이 지난다고 그림이 많은 장은 아니다. 견본보다 진한 판은 선이 있어도 통째로 다시 그린다.
        auto M = Faint();
        M.source_ = std::make_shared<Mark>(Faint());
        M.frame_ = QRectF(M.pattern_.rect());
        M.fitted_ = QRectF(152,278,174,78);
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        for (int I = 0; I < 7; ++I) Pen.fillRect(60,283+I*10,360,2,QColor(222,222,222));
        Pen.end();
        auto Other = M;
        for (int Y = 0; Y < Other.pattern_.height(); ++Y)
            for (int X = 0; X < Other.pattern_.width(); ++X) {
                auto& A = Other.pattern_.scanLine(Y)[4*X+3];
                A = uchar(std::min(255.,A*1.46));
            }
        const auto Page = Shifted(Clean,Other,{152,278},1,1);
        const auto Done = RepairMarks(Page,Page.size(),{M},{});
        QCOMPARE(Done.items_.size(),1);
        QVERIFY2(Done.items_.first().state_ == MarkRepair::State::Covered,
            qPrintable(QString("%1 %2").arg(int(Done.items_.first().state_)).arg(Done.items_.first().residual_)));
    }
    void darkPrintUnderPlate()
    {
        // 로고 자체가 아주 진하게 찍히면 그 획도 대사만큼 검다. 견본의 획 위에 있으므로 원화로 지키지 않는다.
        // 로고가 토막 낸 칸 선도 조각을 남기지 않고 모형이 잇게 둔다.
        auto M = Faint();
        M.source_ = std::make_shared<Mark>(Faint());
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.fillRect(120,340,240,2,Qt::black);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152,278},1,3.6);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.holes_.isEmpty());
        const auto Shown = Done.image_.isNull() ? Page : Done.image_;
        int Left = 0;
        for (int Y = 279; Y < 354; ++Y)
            for (int X = 153; X < 324; ++X) {
                if (InHole(Done,{X,Y})) QVERIFY2(Redrawn(Done,{X,Y}),qPrintable(QString("%1,%2").arg(X).arg(Y)));
                Left += !Redrawn(Done,{X,Y}) && std::abs(Y-340) > 3 && qGray(Shown.pixel(X,Y)) < 215;
            }
        QVERIFY2(Left < 100,qPrintable(QString::number(Left)));
    }
    void speckleOnPaper()
    {
        // 바깥의 종이가 매끈하면 표식 자리의 잔점은 원화의 질감이 아니라 견본의 흠이다.
        const QRect Window(0,0,200,90);
        const auto Ink = detail::Place(Glyphs({140,50},1),QRectF(20,20,140,50),Window);
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(QColor(250,250,250));
        uint Seed = 5;
        for (int Y = 21; Y < 69; ++Y)
            for (int X = 21; X < 159; ++X) {
                Seed = Seed*1664525u+1013904223u;
                const int V = 244+int(Seed>>28)%12;
                Page.setPixel(X,Y,qRgb(V,V,V));
            }
        detail::Flatten(Page,Ink,detail::Plane(Window.size()),{});
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X)
                QVERIFY2(std::abs(qGray(Page.pixel(X,Y))-250) <= 2,qPrintable(QString("%1,%2 = %3").arg(X).arg(Y).arg(qGray(Page.pixel(X,Y)))));
    }
    // 종이결이 있는 회색 바탕. 이웃 화소와 이어진 JPEG 잡음처럼 가로로 두 화소씩 같은 값을 쓴다.
    static QImage Grained(QSize Size, int Level, int Spread, QImage::Format Format)
    {
        QImage Out(Size,Format);
        uint Seed = 77;
        for (int Y = 0; Y < Size.height(); ++Y)
            for (int X = 0; X < Size.width(); X += 2) {
                Seed = Seed*1664525u+1013904223u;
                const int V = Level-Spread+int((Seed>>16)%uint(2*Spread+1));
                Out.setPixel(X,Y,qRgb(V,V,V));
                if (X+1 < Size.width()) Out.setPixel(X+1,Y,qRgb(V,V,V));
            }
        return Out;
    }
    void grainUnderMark()
    {
        // 불투명도 .5 를 풀면 종이결도 두 배로 거칠어져 표식 모양이 결로 남는다. 둘레만큼만 낮추고 원화의 선은 남긴다.
        const QRect Window(0,0,200,110);
        const auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
        const auto Clean = Grained(Window.size(),200,8,QImage::Format_RGBA8888);
        const auto Rough = [](const QImage& Image, QRect Area) {
            double Sum = 0;
            int Count = 0;
            for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
                for (int X = Area.left(); X <= Area.right(); ++X) {
                    if (X > 88 && X < 100) continue; // 원화의 세로선
                    Sum += std::abs(2*qGray(Image.pixel(X,Y))-qGray(Image.pixel(X,Y-1))-qGray(Image.pixel(X,Y+1)));
                    ++Count;
                }
            return Sum/Count;
        };
        for (const double Gain : {1.,2.}) {
            auto Page = Clean;
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X) {
                    int V = qGray(Page.pixel(X,Y));
                    if (Ink.data_[size_t(Y)*Page.width()+X][0] > .02f) V = 200+qRound((V-200)*Gain);
                    if (X >= 93 && X < 95) V = 30;
                    Page.setPixel(X,Y,qRgb(V,V,V));
                }
            const auto Before = Page.copy();
            detail::Grain(Page,Ink,detail::Plane(Window.size()),{});
            if (Gain == 1) { QCOMPARE(Page,Before); continue; } // 둘레와 같은 결은 건드리지 않는다.
            const double Inside = Rough(Page,{46,36,108,38}), Usual = Rough(Clean,{46,36,108,38});
            QVERIFY2(Inside < 1.25*Usual && Inside > .7*Usual,qPrintable(QString("%1 of %2").arg(Inside).arg(Usual)));
            for (int Y = 0; Y < Page.height(); ++Y) {
                QVERIFY(qGray(Page.pixel(93,Y)) < 50);
                for (int X = 0; X < Page.width(); ++X)
                    if (Ink.data_[size_t(Y)*Page.width()+X][0] == 0) QCOMPARE(Page.pixel(X,Y),Before.pixel(X,Y));
            }
        }
        // 매끈한 종이를 지나는 색 선의 번짐은 종이결이 아니다. 낮추면 선 둘레에 점이 흩어진다.
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(Qt::white);
        for (int X = 0; X < Page.width(); ++X) {
            Page.setPixel(X,52,qRgb(255,255-X%3*7,170-X%5*9));
            Page.setPixel(X,53,qRgb(250,235,60+X%4*8));
            Page.setPixel(X,54,qRgb(255,255-X%4*6,180-X%3*11));
        }
        const auto Before = Page.copy();
        detail::Grain(Page,Ink,detail::Plane(Window.size()),{});
        QCOMPARE(Page,Before);
    }
    void lineBetweenRoughCells()
    {
        // 거친 질감 사이에 매끈한 칸이 몇 개만 있으면 그 칸을 지나는 선이 짧은 토막으로 보인다. 로고의 조각으로 알고 지우지 않는다.
        // 옅은 선은 획보다 어두워지지 않으므로 밝기만으로는 원화임이 드러나지 않는다.
        for (const auto [Size,Shade] : {std::pair(46,15),std::pair(70,15),std::pair(46,165),std::pair(70,165)}) {
            const QRect Window(0,0,200,110), Calm(88-Size/2,56-Size/2,Size,Size);
            auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
            for (auto& D : Ink.data_) if (D[0] > .02f) D = {.8f,.8f*150,.8f*150,.8f*150};
            const auto Rough = Grained(Window.size(),200,45,QImage::Format_RGBA8888);
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X)
                    Page.setPixel(X,Y,Y == 55 || Y == 56 ? qRgb(Shade,Shade,Shade) : Calm.contains(X,Y) ? qRgb(255,255,255) : Rough.pixel(X,Y));
            detail::Flatten(Page,Ink,detail::Plane(Window.size()),{},true);
            for (int X = 0; X < Page.width(); ++X)
                for (const int Y : {55,56}) QVERIFY2(qGray(Page.pixel(X,Y)) < Shade+45,qPrintable(QString("%1: %2,%3: %4").arg(Size).arg(X).arg(Y).arg(qGray(Page.pixel(X,Y)))));
        }
    }
    void scrapsOnPlainPaper()
    {
        // 흰 종이에 남은 획 조각은 바로 곁에 바탕을 모르는 화소가 섞여 있어도 원화의 선이 아니다.
        const QRect Window(0,0,200,110);
        auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
        for (auto& D : Ink.data_) if (D[0] > .02f) D = {.8f,.8f*60,.8f*60,.8f*60};
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(Qt::white);
        // 획이 빽빽한 곳의 한가운데는 둘레에 종이가 거의 보이지 않아 화소의 바탕을 모른다. 자국이므로 원래 화면이 획보다 어둡지는 않다.
        for (int Y = 45; Y < 65; ++Y)
            for (int X = 84; X < 104; ++X) if ((X+Y)%7) Page.setPixel(X,Y,qRgb(165,165,165));
        detail::Flatten(Page,Ink,detail::Plane(Window.size()),{},true);
        int Left = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) Left += qGray(Page.pixel(X,Y)) < 230;
        QVERIFY2(Left < 30,qPrintable(QString::number(Left)));
    }
    void artUnderDarkStroke()
    {
        // 짙은 획 밑의 말줄임표와 가는 선은 획만 한 짙기의 조각이지만, 원래 화면이 획보다 더 어두웠으므로 원화다.
        // 획이 없는 줄로 알고 되살린 획의 끄트머리는 원래 화면이 획만큼만 어둡다.
        const QRect Window(0,0,200,110);
        const auto Covered = [](int X, int Y) { return Y >= 34 && Y < 76 && X >= 44 && X < 156 && (X-44)%16 < 6; };
        const auto Ink = Bars(Window.size(),.55f,10,Covered);
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        Page.fill(Qt::white);
        const QPoint Dots[] = {{46,40},{78,40},{110,40},{142,40}}, Scraps[] = {{66,66},{98,66},{130,66}};
        for (const auto P : Dots)
            for (const auto D : {QPoint(0,0),QPoint(1,0),QPoint(0,1),QPoint(1,1)}) Page.setPixel(P+D,qRgb(9,9,9));
        for (const auto P : Scraps) for (const int X : {0,1}) Page.setPixel(P+QPoint(X,0),qRgb(125,125,125));
        detail::Flatten(Page,Ink,detail::Plane(Window.size()),{},true);
        for (const auto P : Dots) QVERIFY2(qGray(Page.pixel(P)) < 60,qPrintable(QString("%1,%2").arg(P.x()).arg(P.y())));
        int Left = 0;
        for (const auto P : Scraps) Left += qGray(Page.pixel(P)) < 230;
        QVERIFY2(Left == 0,qPrintable(QString::number(Left)));
    }
    void straightBorderUnderPlate()
    {
        // 검은 칸과 흰 여백이 맞닿은 줄은 두 색의 중간이다. 획이 지나간 화소만 한쪽 색으로 붙이면 곧은 경계가 톱니가 된다.
        const QRect Window(0,0,200,110);
        auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
        for (auto& D : Ink.data_) if (D[0] > .02f) D = {.55f,.55f*90,.55f*90,.55f*90};
        for (const int Middle : {70,130,190}) {
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X) {
                    const int V = Y < 55 ? 0 : Y == 55 ? Middle : Y == 66 || Y == 67 ? 0 : 255;
                    Page.setPixel(X,Y,qRgb(V,V,V));
                }
            detail::Flatten(Page,Ink,detail::Plane(Window.size()),{},true);
            for (int X = 0; X < Page.width(); ++X) {
                QVERIFY2(std::abs(qGray(Page.pixel(X,55))-Middle) < 3,qPrintable(QString("%1: %2 %3").arg(Middle).arg(X).arg(qGray(Page.pixel(X,55)))));
                for (const int Y : {54,66,67}) QVERIFY2(qGray(Page.pixel(X,Y)) < 3,qPrintable(QString("%1: %2,%3").arg(Middle).arg(X).arg(Y)));
                for (const int Y : {56,65,68}) QVERIFY2(qGray(Page.pixel(X,Y)) > 252,qPrintable(QString("%1: %2,%3").arg(Middle).arg(X).arg(Y)));
            }
        }
    }
    void worseRefit()
    {
        // 배운 견본이 거의 맞는데 내장 견본에 다시 맞춘 것이 훨씬 어긋나면, 멀쩡한 자리를 다시 그리지 않고 배운 견본으로 되살린다.
        auto M = Faint();
        auto Other = Faint();
        Other.pattern_ = Other.pattern_.flipped(Qt::Vertical);
        M.source_ = std::make_shared<Mark>(Other);
        M.frame_ = QRectF(M.pattern_.rect());
        M.exact_ = true;
        M.samples_ = M.pages_ = 8;
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        const auto Page = Shifted(Clean,M,M.center_-QRectF(M.pattern_.rect()).center(),1,1.1);
        const auto Done = RepairMarks(Page,Page.size(),{M},{});
        QCOMPARE(Done.items_.size(),1);
        QVERIFY2(Done.items_.first().state_ == MarkRepair::State::Restored && Done.holes_.isEmpty() && !Done.image_.isNull(),
            qPrintable(QString("%1 %2").arg(int(Done.items_.first().state_)).arg(Done.items_.first().residual_)));
        int Worst = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) Worst = std::max(Worst,255-qGray(Done.image_.pixel(X,Y)));
        QVERIFY2(Worst < 12,qPrintable(QString::number(Worst)));
    }
    void halftoneBesidePaper()
    {
        // 흰 종이와 옅은 망점이 한 칸에 섞이면 종이에 남은 획만 지운다. 망점의 밝은 점까지 바탕으로 보면 망점이 평평해진다.
        const QRect Window(0,0,200,110);
        auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
        for (auto& D : Ink.data_) if (D[0] > .02f) D = {.7f,.7f*20,.7f*20,.7f*20};
        const auto Dots = [](int X, int Y) { return (X/2+Y/2)%2 ? 205 : 235; };
        QImage Page(Window.size(),QImage::Format_RGBA8888);
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                const bool Stain = X < 96 && Ink.data_[size_t(Y)*Page.width()+X][0] > .02f && (X+5*Y)%13 == 0;
                const int V = X >= 100 ? Dots(X,Y) : Stain ? 238 : 255;
                Page.setPixel(X,Y,qRgb(V,V,V));
            }
        detail::Flatten(Page,Ink,detail::Plane(Window.size()),{},false,4);
        int Flat = 0, Left = 0;
        for (int Y = 30; Y < 80; ++Y)
            for (int X = 40; X < 160; ++X) {
                const int V = qGray(Page.pixel(X,Y));
                if (X >= 104) Flat += std::abs(V-Dots(X,Y)) > 8;
                else if (X < 96) Left += V < 248;
            }
        QVERIFY2(Flat < 60,qPrintable(QString::number(Flat)));
        QVERIFY2(Left < 20,qPrintable(QString::number(Left)));
    }
    void lettersInRoughGrain()
    {
        // 결이 거친 표지에서는 흰 글자의 획도 결과 비슷한 크기로 벗어난다. 결은 낮추되 글자는 어두워지지 않는다.
        const QRect Window(0,0,200,110);
        const auto Ink = detail::Place(Glyphs({120,50},1),QRectF(40,30,120,50),Window);
        const auto Base = Grained(Window.size(),90,20,QImage::Format_RGBA8888);
        const auto Letter = [](int X, int Y) { return Y >= 40 && Y < 70 && X >= 50 && X < 150 && (X%14 < 2 || (Y%12 < 2 && X%14 < 9)); };
        auto Page = Base;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                int V = qGray(Page.pixel(X,Y));
                if (Ink.data_[size_t(Y)*Page.width()+X][0] > .02f) V = std::clamp(90+2*(V-90),0,255);
                if (Letter(X,Y)) V = 245;
                Page.setPixel(X,Y,qRgb(V,V,V));
            }
        const auto Before = Page.copy();
        detail::Grain(Page,Ink,detail::Plane(Window.size()),{});
        int Changed = 0, Dim = 0, Count = 0;
        for (int Y = 40; Y < 70; ++Y)
            for (int X = 50; X < 150; ++X) {
                if (Letter(X,Y)) { ++Count; Dim += qGray(Page.pixel(X,Y)) < 225; }
                else Changed += Page.pixel(X,Y) != Before.pixel(X,Y);
            }
        QVERIFY2(Changed > 300,qPrintable(QString::number(Changed)));
        QVERIFY2(Dim*50 < Count,qPrintable(QString("%1 of %2").arg(Dim).arg(Count)));
    }
    void wordmarkSpeck()
    {
        // 몇 장으로 만든 글자 표식의 견본에는 획에서 떨어진 옅은 잡티가 섞인다. 잿빛 종이에서 그만큼 얼룩을 만들지 않는다.
        const QRect Speck(196,14,56,26);
        QImage Stamp;
        const auto Mark = Wordmark(Speck,Stamp);
        const auto Clean = Grained(Mark.page_,170,10,QImage::Format_RGB32);
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.drawImage(100,300,Stamp);
        Pen.end();
        const auto Found = RecognizeMarks({0,Page,Page.size()},{Mark},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        double Away = 0;
        const auto Area = Speck.translated(100,300).adjusted(3,3,-3,-3);
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
            for (int X = Area.left(); X <= Area.right(); ++X) Away += qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y));
        Away /= Area.width()*Area.height();
        QVERIFY2(std::abs(Away) < 2,qPrintable(QString::number(Away)));
    }
    void colorNoiseOnGrayPage()
    {
        // 색 잡음이 심한 JPEG 도 이웃과 합치면 잿빛인 장이다. 붉은 로고를 뺀 자리에 분홍이나 하늘색을 남기지 않는다.
        QImage Stamp;
        const auto Mark = Wordmark({},Stamp);
        auto Clean = Grained(Mark.page_,190,8,QImage::Format_RGB32);
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X) {
                const int V = qGray(Clean.pixel(X,Y)), D = (X+Y)%2 ? 2 : -2;
                Clean.setPixel(X,Y,qRgb(V+D,V,V-D));
            }
        auto Page = Clean;
        QPainter Pen(&Page);
        Pen.drawImage(100,300,Stamp);
        Pen.end();
        const auto Found = RecognizeMarks({0,Page,Page.size()},{Mark},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        double Tint = 0;
        int Count = 0;
        for (int Y = 0; Y < Stamp.height(); ++Y)
            for (int X = 0; X < Stamp.width(); ++X) {
                if (qAlpha(Stamp.pixel(X,Y)) < 100 || InHole(Done,{100+X,300+Y})) continue;
                const auto C = Done.image_.pixel(100+X,300+Y);
                Tint += std::abs(qRed(C)-qGreen(C))+std::abs(qBlue(C)-qGreen(C));
                ++Count;
            }
        QVERIFY(Count > 500);
        QVERIFY2(Tint/Count < 2,qPrintable(QString::number(Tint/Count)));
    }
    // 가로로 긴 붉은 글자 표식. Stamp 에는 실제로 찍히는 모습을, 견본에는 Speck 자리의 옅은 잡티까지 담는다.
    static Mark Wordmark(QRect Speck, QImage& Stamp)
    {
        auto Mark = Faint();
        Mark.id_ = QStringLiteral("logo:word");
        QImage Word(260,56,QImage::Format_RGBA8888);
        Word.fill(Qt::transparent);
        QPainter Pen(&Word);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        for (int I = 0; I < 11; ++I) {
            Pen.fillRect(6+I*16,12,4,26,QColor(200,60,60,140));
            Pen.fillRect(6+I*16,12+I%3*11,11,4,QColor(200,60,60,140));
        }
        Stamp = Word.copy();
        if (!Speck.isEmpty()) Pen.fillRect(Speck,QColor(255,255,255,24));
        Pen.end();
        Mark.pattern_ = Word;
        Mark.mask_ = Stamp.convertToFormat(QImage::Format_Alpha8).copy();
        Mark.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        Mark.hole_ = Mark.mask_;
        Mark.center_ = QPointF(100,300)+QRectF(Word.rect()).center();
        return Mark;
    }
    void faintLineUnderMark_data()
    {
        QTest::addColumn<QPointF>("From");
        QTest::addColumn<QPointF>("To");
        QTest::addColumn<int>("Level");
        QTest::newRow("diagonal") << QPointF(130,262) << QPointF(345,372) << 215;
        QTest::newRow("steep") << QPointF(262,250) << QPointF(222,380) << 215;
        QTest::newRow("flat") << QPointF(120,338) << QPointF(360,346) << 205;
        QTest::newRow("fainter") << QPointF(130,262) << QPointF(345,372) << 228;
    }
    void faintLineUnderMark()
    {
        // 원판과 글자 밑을 지나는 옅은 선은 되살린 뒤의 옅은 자국과 짙기가 비슷하다. 길게 이어지므로 원화로 알아보고 남긴다.
        QFETCH(QPointF,From);
        QFETCH(QPointF,To);
        QFETCH(int,Level);
        const auto M = Faint();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.setPen(QPen(QColor(Level,Level,Level),1.6));
        Pen.drawLine(From,To);
        Pen.end();
        const auto Page = Shifted(Clean,M,{152.3,278.4},1,1.1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        const auto Way = (To-From)/std::hypot((To-From).x(),(To-From).y());
        const QPointF Across(-Way.y(),Way.x());
        const auto Dark = [&](const QImage& Image, QPointF P) {
            int Least = 255;
            for (const double Off : {-1.,-.5,0.,.5,1.}) Least = std::min(Least,qGray(Image.pixel((P+Off*Across).toPoint())));
            return 255-Least;
        };
        int Count = 0, Lost = 0;
        for (double T = 0; T < std::hypot((To-From).x(),(To-From).y()); ++T) {
            const auto P = From+T*Way;
            const auto In = (P-QPointF(152,278)).toPoint();
            if (!M.pattern_.rect().contains(In) || !qAlpha(M.pattern_.pixel(In)) || InHole(Done,P.toPoint())) continue;
            ++Count;
            Lost += Dark(Done.image_,P) < Dark(Clean,P)/2;
        }
        QVERIFY(Count > 40);
        QVERIFY2(Lost*20 < Count,qPrintable(QString("%1 / %2").arg(Lost).arg(Count)));
    }
    void letterTopsAreNoLine()
    {
        // 견본의 문구가 조금 다르면 글자의 윗단이 늘어선 자국이 한 줄로 이어진다. 표식 밖으로 나가지 않으므로 원화의 선이 아니다.
        // 같은 줄이라도 표식 밖에서부터 이어져 오거나 자국일 수 없을 만큼 짙으면 원화다.
        const QRect Window(0,0,200,90);
        QImage Pattern(130,50,QImage::Format_RGBA8888);
        Pattern.fill(Qt::transparent);
        QPainter Pen(&Pattern);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        Pen.fillRect(4,10,122,34,QColor(90,90,90,30));
        for (int I = 0; I < 9; ++I) Pen.fillRect(8+I*13,16,6,24,QColor(60,60,60,120));
        Pen.end();
        const auto Ink = detail::Place(Pattern,QRectF(35,20,130,50),Window);
        const auto Count = [&](int From, int To, int Level, bool Loose) {
            QImage Page(Window.size(),QImage::Format_RGBA8888);
            Page.fill(Qt::white);
            for (int X = From; X < To; ++X) Page.setPixel(X,32,qRgb(Level,Level,Level));
            const auto Lines = detail::Threads(Page,Ink,detail::Plane(Window.size()),{},Loose);
            int Found = 0;
            for (int X = 45; X < 155; ++X) Found += Lines.constScanLine(32)[X] != 0;
            return Found;
        };
        QCOMPARE(Count(42,158,211,true),0);
        QVERIFY(Count(42,158,211,false) > 100);
        QVERIFY(Count(8,192,211,true) > 100);
        QVERIFY(Count(42,158,90,true) > 100);
        // 아주 옅으면 이 책에서 배운 견본이라도 표식 밖에서 보여야 한다.
        QCOMPARE(Count(42,158,248,false),0);
        QVERIFY(Count(8,192,248,false) > 80);
    }
    void boldWordmark_data()
    {
        QTest::addColumn<QColor>("Ink");
        QTest::addColumn<bool>("Bold");
        QTest::newRow("dark") << QColor(120,30,40,140) << true;
        QTest::newRow("pale") << QColor(240,110,110,120) << false;
    }
    void boldWordmark()
    {
        // 글자뿐이고 짙은 로고는 견본의 짙기가 조금만 달라도 되살린 자리에 글자 모양이 남는다. 고른 종이 위의 획은 종이색으로 덮고,
        // 망점 위의 획은 모형에 맡긴다. 옅은 로고는 그대로 되살린다.
        QFETCH(QColor,Ink);
        QFETCH(bool,Bold);
        auto M = Faint();
        M.id_ = QStringLiteral("logo:word");
        QImage Word(260,56,QImage::Format_RGBA8888);
        Word.fill(Qt::transparent);
        QPainter Pen(&Word);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        for (int I = 0; I < 14; ++I) {
            Pen.fillRect(8+I*17,12,5,30,Ink);
            Pen.fillRect(8+I*17,12+I%3*12,12,5,Ink);
        }
        Pen.end();
        M.pattern_ = Word;
        M.mask_ = detail::Plane(Word.size());
        for (int Y = 0; Y < Word.height(); ++Y)
            for (int X = 0; X < Word.width(); ++X) if (qAlpha(Word.pixel(X,Y))) M.mask_.scanLine(Y)[X] = 255;
        M.mask_ = detail::Expand(M.mask_,2,2);
        M.hole_ = M.mask_.copy();
        M.center_ = QPointF(230,328);
        M.fitted_ = {};
        M.source_ = std::make_shared<Mark>(M);
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 230; X < Clean.width(); ++X) if ((X+Y)%4 < 2 && (X-Y+1000)%4 < 2) Clean.setPixel(X,Y,qRgb(90,90,90));
        QPainter Rule(&Clean);
        Rule.fillRect(228,0,3,Clean.height(),Qt::black);
        Rule.end();
        const auto Page = Shifted(Clean,M,{100,300},1,1.12);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Paper = 0, Toned = 0, Dirty = 0, Left = 0;
        for (int Y = 0; Y < Word.height(); ++Y)
            for (int X = 0; X < Word.width(); ++X) {
                if (qAlpha(Word.pixel(X,Y)) < 100) continue;
                const QPoint P(100+X,300+Y);
                if (P.x() < 205) { ++Paper; Dirty += InHole(Done,P) || qGray(Done.image_.pixel(P)) < 250; }
                else if (P.x() > 245) { ++Toned; Left += !InHole(Done,P); }
            }
        QVERIFY(Paper > 800 && Toned > 800);
        QCOMPARE(Dirty,0);
        QVERIFY2(Bold ? Left == 0 : Left*2 > Toned,qPrintable(QString("%1 / %2").arg(Left).arg(Toned)));
    }
    void lineUnderBoldWordmark()
    {
        // 이 책에서 배운 짙은 글자 로고도 화소 자리가 조금 어긋난 장에서는 획을 골라 다시 그린다. 그 아래로 길게 지나는 선을
        // 종이색으로 덮어 끊지 않는다. 되살린 선이 없으면 모형이 잇도록 구멍으로 남긴다.
        auto M = Faint();
        M.id_ = QStringLiteral("logo:word");
        QImage Word(300,56,QImage::Format_RGBA8888);
        Word.fill(Qt::transparent);
        QPainter Pen(&Word);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        for (int I = 0; I < 14; ++I) Pen.fillRect(12+I*20,10,6,36,QColor(120,30,40,140));
        // 글자의 가로획이 선과 나란히 이어지면 획을 구멍으로 넘긴 뒤에는 선이 지난다는 것을 알 수 없다.
        Pen.fillRect(12,24,266,9,QColor(120,30,40,140));
        Pen.end();
        M.pattern_ = Word;
        M.mask_ = detail::Plane(Word.size());
        for (int Y = 0; Y < Word.height(); ++Y)
            for (int X = 0; X < Word.width(); ++X) if (qAlpha(Word.pixel(X,Y))) M.mask_.scanLine(Y)[X] = 255;
        M.mask_ = detail::Expand(M.mask_,2,2);
        M.hole_ = M.mask_.copy();
        M.center_ = QPointF(250,328);
        M.samples_ = 12;
        M.fitted_ = {};
        M.source_ = std::make_shared<Mark>(M);
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Rule(&Clean);
        Rule.fillRect(0,327,Clean.width(),2,QColor(40,40,40));
        Rule.end();
        const auto Page = Shifted(Clean,M,{100.5,300},1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Line = 0, Broken = 0, Dirty = 0;
        for (int Y = 0; Y < Word.height(); ++Y)
            for (int X = 0; X < Word.width(); ++X) {
                if (qAlpha(Word.pixel(X,Y)) < 100) continue;
                const QPoint P(100+X,300+Y);
                if (P.y() == 327 || P.y() == 328) { ++Line; Broken += !InHole(Done,P) && qGray(Done.image_.pixel(P)) > 110; }
                else if (std::abs(P.y()-327) > 5) Dirty += !InHole(Done,P) && qGray(Done.image_.pixel(P)) < 250;
            }
        QCOMPARE(Line,266*2);
        QCOMPARE(Broken,0);
        QCOMPARE(Dirty,0);
    }
    void paleOpaqueNumber()
    {
        // 견본에서 밑을 모르는 번호는 짙기를 크게 낮춰 맞춘 장에서도 구멍이다. 되살린 것으로 치면 그 자리의 결이 몇 배로 튄다.
        auto M = Faint();
        const QRect Number(24,30,40,16);
        auto Hard = M.pattern_.copy();
        for (int Y = Number.top(); Y <= Number.bottom(); ++Y)
            for (int X = Number.left(); X <= Number.right(); ++X) Hard.setPixel(X,Y,qRgba(120,120,120,255));
        M.pattern_ = Hard;
        M.mask_ = detail::Plane(Hard.size());
        for (int Y = 0; Y < Hard.height(); ++Y)
            for (int X = 0; X < Hard.width(); ++X) if (qAlpha(Hard.pixel(X,Y))) M.mask_.scanLine(Y)[X] = 255;
        M.hole_ = M.mask_.copy();
        M.fitted_ = {};
        M.source_ = std::make_shared<Mark>(M);
        M.frame_ = QRectF(M.pattern_.rect());
        QImage Clean(M.page_,QImage::Format_RGB32);
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X) Clean.setPixel(X,Y,(X+Y)%4 < 2 && (X-Y+1000)%4 < 2 ? qRgb(150,150,150) : qRgb(225,225,225));
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        const auto Page = Shifted(Clean,M,At,1,.74);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        int Open = 0;
        const auto Box = Number.translated(At.toPoint());
        for (int Y = Box.top(); Y <= Box.bottom(); ++Y)
            for (int X = Box.left(); X <= Box.right(); ++X) Open += InHole(Done,{X,Y});
        QVERIFY2(Open*10 > Number.width()*Number.height()*9,qPrintable(QString("%1").arg(Open)));
    }
    void lineAcrossWideHole()
    {
        // 넓은 구멍의 한가운데는 둘레에서 멀어 종이처럼 보인다. 양쪽으로 이어지는 선이 지나는 칸은 종이색으로 덮지 않고 모형에 맡긴다.
        QImage Window(180,72,QImage::Format_RGBA8888);
        Window.fill(Qt::white);
        for (int X = 0; X < 180; ++X) Window.setPixel(X,40,qRgb(120,120,120));
        auto Art = detail::Plane(Window.size()), Holes = detail::Plane(Window.size());
        detail::Layer Ink{Window.size(),std::vector<std::array<float,4>>(180*72)};
        for (int Y = 6; Y < 66; ++Y)
            for (int X = 48; X < 132; ++X) {
                Holes.scanLine(Y)[X] = 255;
                Ink.data_[size_t(Y)*180+X] = {1,0,0,0};
                Window.setPixel(X,Y,qRgb(0,0,0));
            }
        std::fill_n(Art.scanLine(40),180,uchar(255));
        detail::FillFlat(Window,Ink,Art,Holes,{});
        for (int X = 48; X < 132; ++X) {
            QVERIFY2(Holes.constScanLine(40)[X],qPrintable(QString::number(X)));
            if (X >= 60 && X < 120) QVERIFY2(!Holes.constScanLine(14)[X] && qGray(Window.pixel(X,14)) > 250,qPrintable(QString::number(X)));
        }
    }
    void colorNoiseOnNightPage()
    {
        // 어두운 한 색의 장을 JPEG 로 눌러 놓으면 불투명한 표식을 되살리면서 색 잡음도 몇 배로 커진다. 로고 자리가 둘레보다 얼룩지지 않아야 한다.
        QImage Stamp;
        auto M = Wordmark({},Stamp);
        QImage Page(M.page_,QImage::Format_RGB32);
        Page.fill(QColor(38,20,10));
        QPainter Pen(&Page);
        Pen.drawImage(100,300,Stamp);
        Pen.end();
        uint Seed = 11;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                const auto Noise = [&] { Seed = Seed*1664525u+1013904223u; return int((Seed>>16)%9)-4; };
                const auto C = Page.pixel(X,Y);
                const int R = Noise(), G = Noise(), B = Noise();
                Page.setPixel(X,Y,qRgb(std::clamp(qRed(C)+R,0,255),std::clamp(qGreen(C)+G,0,255),std::clamp(qBlue(C)+B,0,255)));
            }
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Count = 0, Rough = 0;
        for (int Y = 0; Y < Stamp.height(); ++Y)
            for (int X = 0; X < Stamp.width(); ++X) {
                if (qAlpha(Stamp.pixel(X,Y)) < 100 || InHole(Done,{100+X,300+Y})) continue;
                const auto C = Done.image_.pixel(100+X,300+Y);
                ++Count;
                Rough += std::max({std::abs(qRed(C)-38),std::abs(qGreen(C)-20),std::abs(qBlue(C)-10)}) > 5;
            }
        QVERIFY(Count > 500);
        QVERIFY2(Rough*50 < Count,qPrintable(QString("%1 / %2").arg(Rough).arg(Count)));
    }
    // 이 책에서 배워 화소까지 맞는 표식. 자리와 크기를 장에서 다시 맞추지 않는다.
    static Mark Known(int Style = Badge)
    {
        auto M = Model(Style);
        M.samples_ = M.pages_ = 12;
        M.source_ = std::make_shared<Mark>(M);
        M.frame_ = QRectF(M.pattern_.rect());
        return M;
    }
    void wovenGround_data()
    {
        QTest::addColumn<bool>("Learned");
        QTest::addColumn<int>("Light");
        QTest::addColumn<int>("Dark");
        QTest::newRow("learned-pale") << true << 252 << 214;
        QTest::newRow("learned-gray") << true << 214 << 184;
        QTest::newRow("learned-night") << true << 58 << 34;
        QTest::newRow("fresh-pale") << false << 252 << 206;
        QTest::newRow("fresh-gray") << false << 214 << 176;
        // 종이에 가까운 옅은 망점. 점마다 잡음의 한계를 겨우 넘어 안에서는 덜 흔들려 보인다.
        QTest::newRow("fresh-faint") << false << 236 << 222;
    }
    void wovenGround()
    {
        // 옅은 망점은 바탕과 조금만 다른 점들이라 남은 자국처럼 보인다. 둘레에도 같은 결이 있으면 한 색으로 칠하지 않는다.
        QFETCH(bool,Learned);
        QFETCH(int,Light);
        QFETCH(int,Dark);
        const auto M = Learned ? Known() : Faint();
        QImage Clean(M.page_,QImage::Format_RGB32);
        for (int Y = 0; Y < Clean.height(); ++Y)
            for (int X = 0; X < Clean.width(); ++X) {
                const int V = (X+Y)%6 < 2 && (X-Y+1200)%6 < 2 ? Dark : Light;
                Clean.setPixel(X,Y,qRgb(V,V,V));
            }
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        const auto Page = Shifted(Clean,M,At,1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Dots = 0, Gone = 0;
        for (int Y = 4; Y < M.pattern_.height()-4; ++Y)
            for (int X = 4; X < M.pattern_.width()-4; ++X) {
                const auto P = At.toPoint()+QPoint(X,Y);
                if (qGray(Clean.pixel(P)) != Dark) continue;
                ++Dots;
                Gone += InHole(Done,P) || qGray(Done.image_.pixel(P)) > Dark+(Light-Dark)*.6;
            }
        QVERIFY(Dots > 800);
        QVERIFY2(Gone*100 < Dots*(Learned ? 2 : 12),qPrintable(QString("%1 / %2").arg(Gone).arg(Dots)));
    }
    void grainBetweenStrokes()
    {
        // 획이 빽빽한 글자 밑에만 잔점이 있고 그 바깥은 같은 밝기의 고른 회색이다. 바깥만 보고 고른 바탕으로 칠하면 잔점이 한 색으로 눌린다.
        auto M = Known(Letters);
        M.pattern_.fill(Qt::transparent);
        QPainter Pen(&M.pattern_);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        for (int X = 6; X+4 < M.pattern_.width()-6; X += 10) Pen.fillRect(X,6,4,M.pattern_.height()-12,QColor(120,120,120,115));
        Pen.end();
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_.fill(0);
        M.source_ = std::make_shared<Mark>(M);
        const auto At = (M.center_-QRectF(M.pattern_.rect()).center()).toPoint();
        const auto Grainy = QRect(At,M.pattern_.size()).adjusted(4,4,-4,-4);
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(QColor(226,226,226));
        uint Seed = 5;
        for (int Y = Grainy.top(); Y <= Grainy.bottom(); ++Y)
            for (int X = Grainy.left(); X <= Grainy.right(); ++X) {
                Seed = Seed*1664525u+1013904223u;
                const int V = (Seed>>16)%2 ? 246 : 206;
                Clean.setPixel(X,Y,qRgb(V,V,V));
            }
        const auto Page = Shifted(Clean,M,At,1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Count = 0, Pressed = 0;
        const auto Inner = Grainy.adjusted(8,8,-8,-8);
        for (int Y = Inner.top(); Y <= Inner.bottom(); ++Y)
            for (int X = Inner.left(); X <= Inner.right(); ++X) {
                ++Count;
                Pressed += InHole(Done,{X,Y}) || std::abs(qGray(Done.image_.pixel(X,Y))-qGray(Clean.pixel(X,Y))) > 14;
            }
        QVERIFY(Count > 800);
        QVERIFY2(Pressed*50 < Count,qPrintable(QString("%1 / %2").arg(Pressed).arg(Count)));
    }
    void strokeInHole()
    {
        // 밑을 알 수 없어 구멍으로 둔 번호 자리라도, 로고가 만들 수 있는 것보다 어두운 화소는 원화의 획이다.
        // 둘레가 빈 종이라고 해서 종이색으로 덮지 않는다.
        auto M = Faint();
        QPainter Pen(&M.pattern_);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        Pen.fillRect(60,30,46,20,QColor(168,168,168,232));
        Pen.end();
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_ = M.mask_;
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        QImage Clean(M.page_,QImage::Format_RGB32);
        Clean.fill(Qt::white);
        Pen.begin(&Clean);
        Pen.setPen(QPen(Qt::black,2));
        Pen.drawLine(At+QPointF(74,34),At+QPointF(88,45));
        Pen.end();
        // 짧은 획은 로고에 가려도 로고보다 뚜렷이 어둡게 찍혀 있다.
        auto Page = Shifted(Clean,M,At,1,1);
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) if (qGray(Clean.pixel(X,Y)) < 60) Page.setPixel(X,Y,qRgb(70,70,70));
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Count = 0, Lost = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                if (qGray(Clean.pixel(X,Y)) >= 60) continue;
                ++Count;
                bool Kept = !InHole(Done,{X,Y});
                for (const auto& Hole : Done.holes_)
                    if (const auto In = QPoint(X,Y)-Hole.area_.topLeft(); !Hole.kept_.isNull() && Hole.kept_.rect().contains(In)) Kept |= Hole.kept_.constScanLine(In.y())[In.x()] != 0;
                Lost += !Kept || qGray(Done.image_.pixel(X,Y)) > 110;
            }
        QVERIFY(Count > 20);
        QVERIFY2(Lost == 0,qPrintable(QString("%1 / %2").arg(Lost).arg(Count)));
    }
    void nearlySameWidth()
    {
        // 한 화 안에서도 장의 너비가 한두 화소씩 다르다. 견본의 크기가 그대로 맞으면 배운 견본이므로 획을 통째로 다시 그리지 않는다.
        auto M = Known(Letters);
        M.pattern_.fill(Qt::transparent);
        QPainter Pen(&M.pattern_);
        Pen.setCompositionMode(QPainter::CompositionMode_Source);
        for (int I = 0; I < 9; ++I) {
            Pen.fillRect(8+I*18,14,5,46,QColor(20,20,20,150));
            Pen.fillRect(8+I*18,14+I%3*18,13,5,QColor(20,20,20,150));
        }
        Pen.end();
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_ = M.mask_;
        M.anchor_ = 4;
        M.source_ = std::make_shared<Mark>(M);
        QImage Clean(M.page_.width()-1,M.page_.height(),QImage::Format_RGB32);
        Clean.fill(Qt::white);
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        Pen.begin(&Clean);
        for (int I = 0; I < 4; ++I) Pen.fillRect(QRectF(At+QPointF(30+I*31,20),QSizeF(4,34)),Qt::black);
        Pen.end();
        const auto Page = Shifted(Clean,M,At,1,1);
        const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
        QCOMPARE(Found.size(),1);
        const auto Done = RepairMarks(Page,Page.size(),Found,{});
        QVERIFY(!Done.image_.isNull());
        int Count = 0, Lost = 0;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                if (qGray(Clean.pixel(X,Y)) > 20) continue;
                ++Count;
                Lost += InHole(Done,{X,Y}) || qGray(Done.image_.pixel(X,Y)) > 90;
            }
        QVERIFY(Count > 400);
        QVERIFY2(Lost == 0,qPrintable(QString("%1 / %2").arg(Lost).arg(Count)));
    }
    void artUnderDarkEdition()
    {
        // 견본보다 두 배 넘게 진한 판은 통째로 다시 그린다. 그 밑에 쪽수나 그림이 있으면 함께 사라지므로, 윤곽이 남더라도 되살린다.
        auto M = Faint();
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        M.fitted_ = QRectF(At,M.pattern_.size());
        for (const bool Drawn : {false,true}) {
            QImage Clean(M.page_,QImage::Format_RGB32);
            Clean.fill(Qt::white);
            QPainter Pen(&Clean);
            for (int I = 0; Drawn && I < 5; ++I) {
                Pen.fillRect(QRectF(At+QPointF(22+I*30,6),QSizeF(4,58)),Qt::black);
                Pen.fillRect(QRectF(At+QPointF(22+I*30,30),QSizeF(16,4)),Qt::black);
            }
            Pen.end();
            const auto Page = Shifted(Clean,M,At,1,3.2);
            const auto Found = RecognizeMarks({0,Page,Page.size()},{M},{});
            QCOMPARE(Found.size(),1);
            const auto Done = RepairMarks(Page,Page.size(),Found,{});
            QCOMPARE(Done.items_.size(),1);
            if (!Drawn) { QCOMPARE(Done.items_.first().state_,MarkRepair::State::Covered); continue; }
            int Count = 0, Lost = 0;
            for (int Y = 0; Y < Page.height(); ++Y)
                for (int X = 0; X < Page.width(); ++X) {
                    if (qGray(Clean.pixel(X,Y)) > 20) continue;
                    ++Count;
                    Lost += InHole(Done,{X,Y}) || qGray((Done.image_.isNull() ? Page : Done.image_).pixel(X,Y)) > 90;
                }
            QVERIFY2(Count > 800 && Lost*10 < Count,qPrintable(QString("%1 / %2").arg(Lost).arg(Count)));
        }
    }
    void furnitureInPattern()
    {
        // 짝수 쪽마다 같은 자리에 찍힌 잡지 이름까지 배운 견본은 그것을 지울수록 매끄러워 보인다. 로고만 배운 견본을 고른다.
        auto Clean = Known(), Mixed = Known();
        Clean.id_ = QStringLiteral("clean");
        Mixed.id_ = QStringLiteral("mixed");
        const auto Furnish = [](QImage& Image, QPointF At, QColor Ink) {
            QPainter Pen(&Image);
            Pen.setCompositionMode(QPainter::CompositionMode_Source);
            for (int I = 0; I < 9; ++I) {
                Pen.fillRect(QRectF(At+QPointF(6+I*18,58),QSizeF(4,16)),Ink);
                Pen.fillRect(QRectF(At+QPointF(6+I*18,58),QSizeF(12,4)),Ink);
            }
        };
        Furnish(Mixed.pattern_,{},QColor(0,0,0,250));
        // 여러 장을 겹쳐 배운 견본은 글자의 가장자리까지 조금씩 밴다.
        Mixed.pattern_ = Mixed.pattern_.convertToFormat(QImage::Format_RGBA8888);
        for (int I = 0; I < 9; ++I)
            for (int Y = 58; Y < 74; ++Y)
                for (const int X : {5+I*18,10+I*18}) Mixed.pattern_.setPixelColor(X,Y,QColor(0,0,0,120));
        Mixed.mask_ = Mixed.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        Mixed.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        Mixed.hole_ = Mixed.mask_;
        Mixed.source_ = std::make_shared<Mark>(Mixed);
        const auto At = Clean.center_-QRectF(Clean.pattern_.rect()).center();
        QImage Paper(Clean.page_,QImage::Format_RGB32);
        Paper.fill(Qt::white);
        Furnish(Paper,At,Qt::black);
        for (int I = 0; I < 9; ++I)
            for (int Y = 58; Y < 74; ++Y)
                for (const int X : {5+I*18,10+I*18}) Paper.setPixel(int(At.x())+X,int(At.y())+Y,qRgb(135,135,135));
        const auto Page = Shifted(Paper,Clean,At,1,1);
        for (const auto& Marks : {QList<Mark>{Mixed,Clean},QList<Mark>{Clean,Mixed}}) {
            const auto Places = detail::Locate(Page,Page.size(),Marks,{});
            QCOMPARE(Places.size(),1);
            QCOMPARE(Marks[Places.first().index_].id_,QStringLiteral("clean"));
        }
    }
    void gapInDisc()
    {
        // 학습할 때 있던 칸 선이 이 장에는 없다. 원판 밖까지 이어지는 실제 선은 둔다.
        const QSize Size(96,96);
        detail::Layer Ink{Size,{}};
        Ink.data_.resize(Size.width()*Size.height());
        for (int Y = 20; Y < 76; ++Y)
            for (int X = 12; X < 84; ++X)
                if (X < 50 || X >= 55) Ink.data_[Y*96+X] = {.45f,5,5,5};
        for (bool Rule : {false,true}) {
            QImage Page(Size,QImage::Format_RGBA8888);
            Page.fill(Qt::white);
            for (int Y = Rule ? 0 : 20; Y < (Rule ? 96 : 76); ++Y)
                for (int X = 50; X < 55; ++X) Page.setPixel(X,Y,qRgb(145,145,145));
            detail::Seam(Page,Ink,detail::Plane(Size),{});
            QCOMPARE(qGray(Page.pixel(52,48)),Rule ? 145 : 255);
        }
    }
    void panelUnderDisc()
    {
        // 여러 장에 같은 칸 선이 비쳐도 바로 옆에 반대편 획이 없으면 밀린 글자가 아니다.
        auto M = Known(Letters);
        M.pattern_ = M.pattern_.copy(0,0,148,78);
        M.mask_ = M.mask_.copy(0,0,148,78);
        M.hole_ = M.mask_;
        M.frame_ = QRectF(M.pattern_.rect());
        const auto At = M.center_-M.frame_.center();
        QList<MarkSample> Book;
        for (int I = 0; I < 12; ++I) {
            QImage Clean(M.page_,QImage::Format_RGB32);
            Clean.fill(Qt::white);
            QPainter Pen(&Clean);
            Pen.fillRect(At.x()+32,At.y()+8,80,2,QColor(190,190,190));
            Pen.end();
            Book.append({I,Shifted(Clean,M,At,1,1),M.page_});
        }
        const auto Probe = M;
        QVERIFY(detail::Refine(M,Probe,Book,{}));
        const auto C = M.pattern_.pixelColor(72,8);
        QVERIFY(C.alpha()*(255-qGray(C.rgb()))/255 < 20);
    }
    void paleGradient()
    {
        // 옅은 하늘의 밝기가 이웃한 두 곳에서 다르다. 흰 종이처럼 평평하게 칠하지 않는다.
        const QSize Size(65,65);
        QImage Image(Size,QImage::Format_RGBA8888);
        for (int Y = 0; Y < Image.height(); ++Y)
            for (int X = 0; X < Image.width(); ++X) {
                const int V = std::min(255,230+X/2);
                Image.setPixel(X,Y,qRgb(V,V,V));
            }
        const auto Ink = Bars(Size,.12f,140,[](int,int) { return true; });
        const auto Woven = detail::Woven(Image,{},Image,Ink,detail::Plane(Size),true,{});
        QVERIFY(Woven.constScanLine(32)[32] != 0);
    }
    void singleOpacity()
    {
        // 한 가지 짙기로 만든 판도 실제로 찍힌 획에 더 잘 맞으면 채택한다.
        const auto& Face = Sites[58];
        const auto Pattern = QImage::fromData(QByteArray::fromBase64(Face.pattern_));
        const QSize Size(Face.reference_,1286);
        const QPointF At(Face.x_-Pattern.width()/2.,Face.y_-Pattern.height()/2.);
        QList<MarkSample> Book;
        for (int I = 0; I < 12; ++I) {
            QImage Image(Size,QImage::Format_RGB32);
            Image.fill(Qt::white);
            QPainter Pen(&Image);
            Pen.fillRect(20+I*13,40+I*21,90,60,QColor(90,90,90));
            Pen.drawImage(At,Pattern);
            Pen.end();
            Book.append({I,Image,Size});
        }
        const auto Marks = detail::AdoptSites(Book,{});
        QVERIFY(!Marks.isEmpty());
        QVERIFY(std::any_of(Marks.begin(),Marks.end(),[](const Mark& M) { return M.id_.endsWith(QStringLiteral("#59")); }));
    }
    void slippedLetters_data()
    {
        QTest::addColumn<bool>("Black");
        QTest::addColumn<int>("Base");
        QTest::newRow("paper") << false << 255;
        QTest::newRow("margin") << true << 255;
        QTest::newRow("gray") << true << 150;
    }
    void slippedLetters()
    {
        QFETCH(bool,Black);
        QFETCH(int,Base);
        // 주소의 숫자가 다르면 그 옆의 글자도 한두 화소 밀려 찍힌다. 여러 장에서 똑같이 어긋난 획은 견본의 가장 짙은 획만큼까지 고친다.
        auto Real = Known(Letters), M = Real;
        const auto Print = [Base](QImage& Image, int Slip) {
            Image.fill(Qt::transparent);
            QPainter Pen(&Image);
            Pen.setCompositionMode(QPainter::CompositionMode_Source);
            for (int I = 0; I < 9; ++I) {
                const int X = 8+I*18+(I >= 5 ? Slip : 0);
                Pen.fillRect(X,14,3,46,QColor(10,10,10,Base == 255 ? 100 : 120));
                Pen.fillRect(X,14+I%3*18,12,3,QColor(10,10,10,Base == 255 ? 100 : 120));
            }
        };
        Print(Real.pattern_,2);
        Print(M.pattern_,0);
        for (auto* One : {&Real,&M}) {
            One->mask_ = detail::Plane(One->pattern_.size());
            One->mask_.fill(255);
            One->hole_ = One->mask_;
        }
        const auto At = M.center_-QRectF(M.pattern_.rect()).center();
        QList<MarkSample> Book;
        for (int I = 0; I < 12; ++I) {
            QImage Clean(M.page_,QImage::Format_RGB32);
            Clean.fill(QColor(Base,Base,Base));
            QPainter Pen(&Clean);
            Pen.fillRect(20+I*13,40+I*21,90,60,QColor(90,90,90));
            // 왼쪽에 먹이 넓게 있어도 오른쪽 흰 바탕과 잿빛 바탕 위의 밀린 획은 배운다.
            if (Black) Pen.fillRect(QRect(At.toPoint(),QSize(36,M.pattern_.height())),QColor(80,80,80));
            Pen.end();
            Book.append({I,Shifted(Clean,Real,At,1,1),M.page_});
        }
        const auto Probe = M;
        const auto Differs = [Black,Base](const Mark& A, const Mark& B) {
            int Off = 0;
            for (int Y = 0; Y < A.pattern_.height(); ++Y)
                for (int X = Black ? 80 : 0; X < A.pattern_.width(); ++X) {
                    const auto Shown = [&](const Mark& One) { const auto C = One.pattern_.pixelColor(X,Y); return Base-C.alpha()*(Base-qGray(C.rgb()))/255; };
                    Off += std::abs(Shown(A)-Shown(B)) > 24;
                }
            return Off;
        };
        QVERIFY(detail::Refine(M,Probe,Book,{}));
        QVERIFY2(Differs(M,Real) == 0,qPrintable(QString::number(Differs(M,Real))));
        // 같은 자리에 다른 견본도 남은 화에서는 이만큼 다른 획을 틀린 견본으로 본다. 억지로 맞추면 그 견본이 다른 장까지 가져간다.
        auto Rival = Probe;
        detail::Refine(Rival,Probe,Book,{},false);
        QVERIFY2(Differs(Rival,Real) > 100,qPrintable(QString::number(Differs(Rival,Real))));
    }
    void faceDecides()
    {
        // 획의 점수는 문구가 정하므로 얼굴만 다른 로고끼리 뒤바뀌기 쉽다. 넓은 얼굴까지 맞는 견본을 고르고, 배울 때는 여러 장의 표를 모은다.
        const auto &Words = Sites[19], &Face = Sites[16];
        const QSize Frame(210,210);
        const QPointF Origin(Words.x_-5-Frame.width()/2.,Words.y_-5-Frame.height()/2.);
        const auto Placed = [&](const auto& S) {
            const auto Pattern = QImage::fromData(QByteArray::fromBase64(S.pattern_)).convertToFormat(QImage::Format_ARGB32);
            QImage Out(Frame,QImage::Format_ARGB32_Premultiplied);
            Out.fill(Qt::transparent);
            QPainter Pen(&Out);
            // 평행 이동만 하면 화소에 맞추어 그린다. 사이트가 옮겨 찍으며 반 화소쯤 번진 획이 필요하다.
            Pen.setRenderHint(QPainter::SmoothPixmapTransform);
            Pen.scale(1.0001,1.0001);
            Pen.drawImage(QPointF(S.x_-Pattern.width()/2.,S.y_-Pattern.height()/2.)-Origin,Pattern);
            return Out;
        };
        const auto Lines = Placed(Words), Areas = Placed(Face);
        const auto At = [](const QImage& Image, int X, int Y) { return reinterpret_cast<const QRgb*>(Image.constScanLine(Y))[X]; };
        // 얼굴이 서로 다른 넓은 자리는 Face 를, 획은 대부분 Words 를 따른다.
        auto Wide = detail::Plane(Frame);
        for (const int Sign : {1,-1}) {
            auto Rest = detail::Plane(Frame);
            const auto Depth = [](QRgb P) { return qAlpha(P)-(qRed(P)+qGreen(P)+qBlue(P))/3; };
            for (int Y = 0; Y < Frame.height(); ++Y)
                for (int X = 0; X < Frame.width(); ++X)
                    Rest.scanLine(Y)[X] = Sign*(Depth(At(Areas,X,Y))-Depth(At(Lines,X,Y))) > 16 ? 0 : 255;
            Rest = detail::Expand(Rest,2,2);
            Rest.invertPixels();
            Rest = detail::Expand(Rest,4,4);
            for (int Y = 0; Y < Frame.height(); ++Y)
                for (int X = 0; X < Frame.width(); ++X) Wide.scanLine(Y)[X] |= Rest.constScanLine(Y)[X];
        }
        auto Ink = Lines;
        for (int Y = 0; Y < Frame.height(); ++Y)
            for (int X = 0; X < Frame.width(); ++X) {
                const auto A = At(Lines,X,Y), B = At(Areas,X,Y);
                const auto Mix = [&](int P, int Q) { return Wide.constScanLine(Y)[X] ? Q : (3*P+Q+2)/4; };
                reinterpret_cast<QRgb*>(Ink.scanLine(Y))[X] =
                    qRgba(Mix(qRed(A),qRed(B)),Mix(qGreen(A),qGreen(B)),Mix(qBlue(A),qBlue(B)),Mix(qAlpha(A),qAlpha(B)));
            }
        const auto Right = QStringLiteral("logo:%1#17").arg(QString::fromUtf8(Face.name_));
        const auto Stamp = [&](int I, bool Buried) {
            QImage Page(900,1286,QImage::Format_RGB32);
            Page.fill(Qt::white);
            QPainter Pen(&Page);
            Pen.setPen(QPen(QColor(40,40,40),3));
            Pen.drawRect(40+I%2*20,40,700,1000);
            Pen.drawLine(70,90+I*31,690,140+I*17);
            // 얼굴이 검은 칸에 묻힌 장은 어느 견본인지 알려 주지 않는다. 여기서는 열여섯 장 가운데 열 장이 그렇다.
            if (Buried) Pen.fillRect(600,900,300,1218-900,QColor(16,16,16));
            Pen.drawImage(Origin,Ink);
            Pen.end();
            return Page;
        };
        QStringList Names;
        for (int I = 0; I < 4; ++I)
            for (const auto& M : SeekSites(Stamp(I,false),{900,1286},true,{})) Names.append(M.id_);
        QVERIFY2(Names.size() == 4 && Names.count(Right) == 4,qPrintable(Names.join(' ')));
        QList<MarkSample> Book;
        for (int I = 0; I < 16; ++I) Book.append({I,Stamp(I,I%8 > 2),QSize(900,1286)});
        Names.clear();
        for (const auto& M : detail::AdoptSites(Book,{})) Names.append(M.id_);
        QVERIFY2(Names == QStringList{Right},qPrintable(Names.join(' ')));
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
