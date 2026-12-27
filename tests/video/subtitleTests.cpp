#include "stdafx.h"
#include "subtitleTests.hpp"
/// 모듈
#include "subtitle/subtitlePaint.hpp"
#include "subtitle/subtitleAss.hpp"
#include "subtitle/subtitleBitmap.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
extern "C"
{
#include <libavcodec/avcodec.h>
}
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QtEndian>
#include <future>
#include <Windows.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

using namespace hc::video;
using namespace hc::video::subtitle;
namespace
{
    bool save(const QString &Path, const QByteArray &Data)
    {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size();
    }

    const QByteArray srt =
        "bad\n00:00:03,000 --> 00:00:06,000\nThird\n\n17\n00:00:01,000 --> 00:00:04,000\n<i><b><u><font "
        "color='#ff0000'>First</font></u></b></i>\n\n00:90:12,000 --> 00:00:51,000\nBad\n";
    const QByteArray smi = "<SAMI><STYLE>.KRCC {lang: ko-KR;} .ENCC {lang:en-US;}</STYLE><BODY>"
                           "<SYNC Start=5000><P Class=KRCC>&nbsp;<p class=ENCC>&nbsp;"
                           "<sync START='1000'><P class=KRCC><font color=red>안녕</font><br>친구<P Class=ENCC>Hello"
                           "<SYNC Start=3000><p Class=ENCC>Bye</BODY></SAMI>";
    const QByteArray header = R"([Script Info]
ScriptType: v4.00+
PlayResX: 640
PlayResY: 360

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,50,&H000000FF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,10,10,10,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
)";
    const QByteArray ass = header + "Dialogue: 0,0:00:01.00,0:00:05.00,Default,,0,0,0,,{\\pos(75,45)}Hello, world\n";

    QByteArray encode(AVCodecID Id)
    {
        auto *Codec = avcodec_find_encoder(Id);
        if (!Codec)
            return {};
        auto *Ctx = avcodec_alloc_context3(Codec);
        const auto Guard = qScopeGuard([&] { avcodec_free_context(&Ctx); });
        Ctx->width = 720;
        Ctx->height = 576;
        Ctx->time_base = {1, 1000};
        if (avcodec_open2(Ctx, Codec, nullptr) < 0)
            return {};
        AVSubtitle Sub{};
        AVSubtitleRect R{};
        AVSubtitleRect *Rect = &R;
        Sub.num_rects = 1;
        Sub.rects = &Rect;
        Sub.end_display_time = 2000;
        R.type = SUBTITLE_BITMAP;
        R.w = 64;
        R.h = 32;
        R.x = 80;
        R.y = 100;
        R.nb_colors = 4;
        QByteArray Pic(R.w * R.h, char(1));
        QRgb Colors[256] = {0, 0xffffffff, 0xff000000, 0xffff0000};
        R.data[0] = reinterpret_cast<uint8_t *>(Pic.data());
        R.linesize[0] = R.w;
        R.data[1] = reinterpret_cast<uint8_t *>(Colors);
        QByteArray Result(65536, Qt::Uninitialized);
        auto Len = avcodec_encode_subtitle(Ctx, reinterpret_cast<uint8_t *>(Result.data()), int(Result.size()), &Sub);
        return Len > 0 ? Result.left(Len) : QByteArray{};
    }

    QByteArray pgs(bool Clear = false)
    {
        QByteArray Data;
        auto Segment = [&](int Type, QByteArray Bytes) {
            Data += char(Type);
            Data += char(Bytes.size() >> 8);
            Data += char(Bytes.size());
            Data += Bytes;
        };
        Segment(0x16, QByteArray::fromHex(Clear ? "02d0024010000100000000" : "02d00240100000800000010000000000500064"));
        if (!Clear)
        {
            Segment(0x17, QByteArray::fromHex("01000050006400080004"));
            Segment(0x14, QByteArray::fromHex("000001eb8080ff"));
            Segment(0x15, QByteArray::fromHex("000000c000002c00080004") +
                              QByteArray::fromHex("01010101010101010000").repeated(4));
        }
        Segment(0x80, {});
        return Data;
    }

    struct FrameClock
    {
        std::chrono::steady_clock::time_point begin_ = std::chrono::steady_clock::now();
        qint64 maxLateUs_ = 0;
        int stalls_ = 0;
        void Wait(int Frame)
        {
            using namespace std::chrono;
            const auto Target = begin_ + microseconds(Frame * 1000000LL / 60);
            std::this_thread::sleep_until(Target);
            const auto Late = steady_clock::now() - Target;
            maxLateUs_ = qMax<qint64>(maxLateUs_, duration_cast<microseconds>(Late).count());
            // Do not burst hundreds of Render calls if the host suspended the test process.
            // Keep every sample and report host scheduling delays separately from subtitle misses.
            if (Late > milliseconds(33))
            {
                begin_ += Late;
                ++stalls_;
            }
        }
    };

    bool red(const QImage &Image)
    {
        for (int Y = 0; Y < Image.height(); ++Y)
            for (int X = 0; X < Image.width(); ++X)
            {
                auto P = Image.pixel(X, Y);
                if (qRed(P) > 210 && qGreen(P) < 40 && qBlue(P) < 40 && qAlpha(P) > 210)
                    return true;
            }
        return false;
    }
} // namespace

void SubtitleTests::encoding_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("body");
    for (auto Name : {"UTF-8", "UTF-16LE", "UTF-16BE", "CP949", "Shift_JIS", "GB18030"})
        QTest::newRow(Name) << QString(Name)
                            << QString(QByteArray(Name) == "Shift_JIS" ? "音楽　映像"
                                       : QByteArray(Name) == "GB18030" ? "文字𠀀"
                                                                       : "봄날");
}
void SubtitleTests::encoding()
{
    QFETCH(QString, name);
    QFETCH(QString, body);
    auto Bytes =
        hc::document::EncodeDocumentText("00:00:00,000 --> 00:00:02,000\n" + body, name, name.startsWith("UTF-16"));
    QVERIFY(Bytes.HasValue());
    auto Parsed = Parse(Bytes.Value(), {}, {});
    QCOMPARE(Parsed.cues_.size(), 1);
    QCOMPARE(Parsed.encoding_, name);
    QCOMPARE(Parsed.cues_.first().text_, body);
    QCOMPARE(Parse(Bytes.Value(), name, {}).cues_.first().text_, body);
}

void SubtitleTests::discovery()
{
    QTemporaryDir Temp;
    auto Dir = Temp.filePath(QString(110, 'a') + "/" + QString(110, 'b') + "/경로',");
    QVERIFY(QDir().mkpath(Dir));
    QVERIFY(save(Dir + "/Film.KOR.SrT", srt));
    QVERIFY(save(Dir + "/film.ja.smi", ass));
    QVERIFY(save(Dir + "/film.ssa", smi));
    QVERIFY(save(Dir + "/FILM2.srt", srt));
    QVERIFY(save(Dir + "/film.backup.srt", srt));
    auto R = CreateSubtitleRenderer();
    auto Found = R->Discover(Dir + "/Film.mkv", 7);
    QCOMPARE(Found.size(), 4);
    QCOMPARE(Found.first().id_, 7);
    QCOMPARE(Found.last().id_, 10);
    for (auto T : Found)
    {
        QString Error;
        QVERIFY(R->Open({}, T, Error));
        if (T.language_ == "ja")
            QCOMPARE(T.format_, "ASS");
    }
    QCOMPARE(SubtitleLanguageName("jpn"), "일본어");
    QCOMPARE(SubtitleLanguageName("ko-KR"), "한국어");
    QCOMPARE(DiscoverSubtitleFile(Dir + "/film.ssa", 12).size(), 2);
}

void SubtitleTests::selection()
{
    QList<SubtitleTrack> Tracks = {{10, "eng"}, {11, "kor"}, {12, "ko-KR"}};
    Tracks[0].default_ = true;
    Tracks[2].forced_ = true;
    QCOMPARE(SelectInitialSubtitle(Tracks, "ko,en"), 12);
    QCOMPARE(SelectInitialSubtitle(Tracks, "en,ko"), 10);
    QCOMPARE(SelectInitialSubtitle(Tracks, "ja"), -1);
    Tracks[1].default_ = true;
    Tracks[2].forced_ = false;
    QCOMPARE(SelectInitialSubtitle(Tracks, "ko"), 11);
}

void SubtitleTests::timing()
{
    auto Parsed = Parse(srt, {}, {});
    QCOMPARE(Parsed.cues_.size(), 2);
    auto C = Parsed.cues_.last();
    QCOMPARE(C.text_, "First");
    QCOMPARE(C.formats_.first().format.fontWeight(), int(QFont::Bold));
    QVERIFY(C.formats_.first().format.fontItalic());
    QVERIFY(C.formats_.first().format.fontUnderline());
    QTemporaryDir Temp;
    auto Path = Temp.filePath("movie.ass");
    QVERIFY(save(Path, srt));
    auto R = CreateSubtitleRenderer();
    R->SetViewport({1920, 1080}, false);
    QString Error;
    auto Tracks = DiscoverSubtitleFile(Path, 4);
    QCOMPARE(Tracks.size(), 1);
    QVERIFY(R->Open({}, Tracks.first(), Error));
    QCOMPARE(SubtitleEncoding(*R), "UTF-8");
    QVERIFY(R->Render(999).isEmpty());
    QCOMPARE(NextSubtitleChange(*R), 1000);
    auto A = R->Render(1000).first();
    QVERIFY(red(A.pixels_));
    QCOMPARE(NextSubtitleChange(*R), 3000);
    QCOMPARE(A.pixels_.cacheKey(), R->Render(2999).first().pixels_.cacheKey());
    QVERIFY(R->Render(3000).first().pixels_.height() > A.pixels_.height());
    QCOMPARE(NextSubtitleChange(*R), 4000);
    QVERIFY(!red(R->Render(4000).first().pixels_));
    QVERIFY(R->Render(6000).isEmpty());
    QCOMPARE(NextSubtitleChange(*R), -1);
    R->Flush();
    QVERIFY(red(R->Render(1600).first().pixels_));
}

void SubtitleTests::sami()
{
    auto Ko = Parse(smi, {}, "ko"), En = Parse(smi, {}, "en");
    QCOMPARE(Ko.classes_, QStringList({"ko", "en"}));
    QCOMPARE(Ko.cues_.size(), 1);
    QCOMPARE(Ko.cues_.first().text_, "안녕\n친구");
    QCOMPARE(Ko.cues_.first().start_, 1000);
    QCOMPARE(Ko.cues_.first().end_, 5000);
    QCOMPARE(En.cues_.size(), 2);
    QCOMPARE(En.cues_.at(1).text_, "Bye");
    QCOMPARE(En.cues_.first().end_, 3000);
    QCOMPARE(Parse("<SYNC Start=10><P>No class", {}, "ja").cues_.size(), 1);
}

void SubtitleTests::webVtt()
{
    auto Parsed = Parse("WEBVTT\n\ncue\n00:01.250 --> 00:02.300 line:20% position:40% size:70% "
                        "align:start\n<c.red>Red</c> &amp; <i>More</i>",
                        {}, {});
    QCOMPARE(Parsed.format_, "VTT");
    QCOMPARE(Parsed.cues_.size(), 1);
    const auto &C = Parsed.cues_.first();
    QCOMPARE(C.start_, 1250);
    QCOMPARE(C.end_, 2300);
    QCOMPARE(C.text_, "Red & More");
    auto Layer = Paint({&C}, {640, 360}, {}, false, false);
    QCOMPARE(Layer.origin_, QPoint(256, 72));
    QVERIFY(red(Layer.pixels_));
}

void SubtitleTests::embedded()
{
    QString Error;
    auto R = CreateSubtitleRenderer();
    R->SetViewport({480, 270}, true);
    for (int Id : {AV_CODEC_ID_SUBRIP, AV_CODEC_ID_WEBVTT, AV_CODEC_ID_MOV_TEXT, AV_CODEC_ID_TEXT})
    {
        QVERIFY(R->OpenEmbedded({}, {}, {Id}, Error));
        const QByteArray Hello =
            Id == AV_CODEC_ID_MOV_TEXT ? QByteArray::fromHex("000548656c6c6f0000") : QByteArray("Hello");
        R->Feed({3000, 500, Hello});
        R->Feed({1000, 0, Hello});
        auto Text = R->Render(2000);
        QCOMPARE(Text.size(), 1);
        QCOMPARE(NextSubtitleChange(*R), 3000);
        R->Flush();
        R->Feed({1000, 0, Hello});
        QCOMPARE(Text.first().pixels_, R->Render(1100).first().pixels_);
        QVERIFY(R->Render(3500).isEmpty());
    }
    auto Ssa = ass;
    Ssa.replace("[V4+ Styles]", "[V4 Styles]");
    auto Parsed = Parse(Ssa, {}, {});
    QCOMPARE(Parsed.format_, "SSA");
    QCOMPARE(Parsed.cues_.first().text_, "Hello, world");
}

void SubtitleTests::appearance()
{
    auto C = Plain("봄날, 漢字 😀 العربية");
    SubtitleStyle Style;
    Style.color_ = "#ff0000";
    Style.background_ = "#80000000";
    auto Img = Paint({&C}, {1920, 1080}, Style, false, false);
    QVERIFY(red(Img.pixels_));
    QCOMPARE(qAlpha(Img.pixels_.pixel(0, 0)), 128);
    QCOMPARE(Img.textPadding_, 5);
    QCOMPARE(Img.origin_.y() + Img.pixels_.height() - Img.textPadding_, 1015);
    auto Flush = Style;
    Flush.bottom_ = 0;
    auto Edge = Paint({&C}, {1920, 1080}, Flush, false, false);
    QCOMPARE(Edge.origin_.y() + Edge.pixels_.height(), 1080);
    QCOMPARE(Edge.pixels_, Img.pixels_);
    auto B = Paint({&C}, {1920, 1080}, Style, true, false);
    QVERIFY(B.pixels_.height() < Img.pixels_.height());
    QVERIFY(!red(B.pixels_));
    bool Yellow = false;
    for (int Y = 0; Y < B.pixels_.height(); ++Y)
        for (int X = 0; X < B.pixels_.width(); ++X)
            Yellow |= B.pixels_.pixel(X, Y) == qRgb(246, 231, 166);
    QVERIFY(Yellow);
    auto Short = Plain("Text");
    Style.font_ = "Arial";
    Style.outline_ = 0;
    for (auto Dpr : {1., 1.5, 2.})
        for (int Size : {28, 56, 112})
            for (bool Second : {false, true})
                for (int H : {135, 270, 810})
                {
                    Style.size_ = Size;
                    const auto Area = QSize(H * 2, H) * Dpr;
                    const bool Small = H < 810;
                    auto L = Paint({&Short}, Area, Style, Second, Small, Dpr);
                    const auto Base = qMax(13 * Dpr, Area.height() * .054);
                    QFont Font(Style.font_);
                    Font.setBold(Style.bold_);
                    Font.setPixelSize(qRound(Base * Size / 56. * (Second ? .78 : 1.)));
                    // Natural text width includes negative right bearings, unlike horizontalAdvance.
                    QTextLayout Reference(Short.text_, Font);
                    Reference.beginLayout();
                    auto Line = Reference.createLine();
                    Line.setLineWidth(Area.width());
                    Reference.endLayout();
                    QCOMPARE(L.pixels_.width(), qCeil(Line.naturalTextWidth()) + 4);
                    QCOMPARE(L.textPadding_, 2);
                    QCOMPARE(Area.height() - L.origin_.y() - L.pixels_.height() + L.textPadding_,
                             qRound(Area.height() * (Small ? .05 : .06)));
                    QVERIFY(L.pixels_.height() - 2 * L.textPadding_ >= qRound(1.35 * Font.pixelSize()));
                }
    Style = {};
    C = Plain(QString("한글과 긴 문장 😀 ").repeated(9));
    auto Pip = Paint({&C}, {240, 135}, Style, false, true);
    QVERIFY(!Pip.pixels_.isNull());
    QVERIFY(QRect(0, 0, 240, 135).contains(QRect(Pip.origin_, Pip.pixels_.size())));
}

void SubtitleTests::assNative_data()
{
    QTest::addColumn<bool>("embeddedTrack");
    QTest::newRow("external") << false;
    QTest::newRow("embedded") << true;
}
void SubtitleTests::assNative()
{
    QFETCH(bool, embeddedTrack);
    QTemporaryDir Temp;
    const auto Path = Temp.filePath("영화's,자막.ass");
    QVERIFY(save(Path, ass));
    auto R = CreateSubtitleRenderer();
    QString Error;
    const auto Dirs = []() { return QDir(QDir::tempPath()).entryList({"hc-ass-*"}, QDir::Dirs); };
    const auto Before = Dirs();
    R->SetViewport({640, 360}, false);
    if (embeddedTrack)
    {
        SubtitleStream S{AV_CODEC_ID_ASS, header};
        QVERIFY(R->OpenEmbedded({}, {}, S, Error));
        R->Feed({1000, 4000, "0,0,Default,,0,0,0,,{\\pos(75,45)}Hello, world"});
    }
    else
    {
        auto Found = DiscoverSubtitleFile(Path, 3);
        QCOMPARE(Found.size(), 1);
        QVERIFY(R->Open({}, Found.first(), Error));
    }
    auto Ready = [&]() {
        auto Layers = R->Render(1200);
        return !Layers.isEmpty() && Layers.first().origin_.x() < 100 && red(Layers.first().pixels_);
    };
    QTRY_VERIFY_WITH_TIMEOUT(Ready(), 5000);
    auto Layer = R->Render(1200).first();
    QCOMPARE(Layer.pixels_.format(), QImage::Format_ARGB32_Premultiplied);
    QCOMPARE(Layer.pixels_.cacheKey(), R->Render(3600).first().pixels_.cacheKey());
    bool Empty = false, Partial = false;
    for (int Y = 0; Y < Layer.pixels_.height(); ++Y)
        for (int X = 0; X < Layer.pixels_.width(); ++X)
        {
            const auto P = Layer.pixels_.pixel(X, Y);
            Empty |= P == 0;
            Partial |= qAlpha(P) > 0 && qAlpha(P) < 255;
            QVERIFY(qRed(P) <= qAlpha(P));
        }
    QVERIFY(Empty && Partial);
    R->Flush();
    QVERIFY(R->Render(6000).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(Ready(), 5000);
    SubtitleStyle Style;
    Style.assNative_ = false;
    R->SetStyle(Style, false);
    QVERIFY(!red(R->Render(1600).first().pixels_));
    R->Close();
    for (const auto &Name : Dirs())
        QVERIFY(Before.contains(Name));
}

void SubtitleTests::animationSeek()
{
    auto R = CreateSubtitleRenderer();
    R->SetViewport({640, 360}, false);
    SubtitleStream S{AV_CODEC_ID_ASS, header};
    QFile Font(qEnvironmentVariable("SystemRoot") + "/Fonts/arial.ttf");
    QVERIFY(Font.open(QIODevice::ReadOnly));
    S.fonts_.append({"../original.ttf", Font.readAll()});
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, S, Error));
    R->Feed({1000, 4000, "0,0,Default,,0,0,0,,{\\move(20,50,420,50)}A"});
    auto At = [&](qint64 T, int X) {
        auto Layers = R->Render(T);
        return !Layers.isEmpty() && red(Layers.first().pixels_) && qAbs(Layers.first().origin_.x() - X) < 10;
    };
    QTRY_VERIFY_WITH_TIMEOUT(At(4500, 370), 5000);
    R->Flush();
    QTRY_VERIFY_WITH_TIMEOUT(At(1500, 70), 5000);
    QCOMPARE(NextSubtitleChange(*R), 1516);
    QTRY_VERIFY_WITH_TIMEOUT(At(3500, 270), 5000);
    R->Flush();
    const auto AfterSeek = R->Render(4800);
    QVERIFY(AfterSeek.isEmpty() || qAbs(AfterSeek.first().origin_.x() - 400) < 10);
    QTRY_VERIFY_WITH_TIMEOUT(At(4800, 400), 5000);
}

void SubtitleTests::overrideEncoding()
{
    QTemporaryDir Temp;
    auto Path = Temp.filePath("file.srt");
    auto Data = hc::document::EncodeDocumentText("00:00:00,000 --> 00:00:02,000\n한글", "CP949", false);
    QVERIFY(Data.HasValue());
    QVERIFY(save(Path, Data.Value()));
    auto R = CreateSubtitleRenderer();
    R->SetViewport({640, 360}, false);
    QString Error;
    auto T = DiscoverSubtitleFile(Path, 1);
    QCOMPARE(T.size(), 1);
    QVERIFY(R->Open({}, T.first(), Error));
    auto Image = R->Render(1000).first().pixels_;
    QVERIFY(QFile::remove(Path));
    SubtitleStyle Style;
    Style.encoding_ = "ISO-8859-1";
    R->SetStyle(Style, false);
    QCOMPARE(SubtitleEncoding(*R), "ISO-8859-1");
    QVERIFY(Image != R->Render(1000).first().pixels_);
    Style.encoding_ = "CP949";
    R->SetStyle(Style, false);
    QCOMPARE(Image, R->Render(1000).first().pixels_);
}

void SubtitleTests::bitmap_data()
{
    QTest::addColumn<int>("codec");
    QTest::newRow("dvd") << int(AV_CODEC_ID_DVD_SUBTITLE);
    QTest::newRow("dvb") << int(AV_CODEC_ID_DVB_SUBTITLE);
    QTest::newRow("pgs") << int(AV_CODEC_ID_HDMV_PGS_SUBTITLE);
}
void SubtitleTests::bitmap()
{
    QFETCH(int, codec);
    bool Pgs = codec == AV_CODEC_ID_HDMV_PGS_SUBTITLE;
    auto Bytes = Pgs ? pgs() : encode(AVCodecID(codec));
    QVERIFY(!Bytes.isEmpty());
    auto R = CreateSubtitleRenderer();
    R->SetViewport({1440, 1152}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {codec, {}, {720, 576}}, Error));
    R->Feed({1000, Pgs ? 0 : 2000, Bytes});
    auto Layers = R->Render(1100);
    QCOMPARE(Layers.size(), 1);
    auto L = Layers.first();
    QCOMPARE(L.origin_, QPoint(160, 200));
    QCOMPARE(L.pixels_.size(), Pgs ? QSize(16, 8) : QSize(128, 64));
    QCOMPARE(L.pixels_.format(), QImage::Format_ARGB32_Premultiplied);
    auto Pixel = L.pixels_.pixel(2, 2);
    QVERIFY(qAlpha(Pixel) > 240 && qRed(Pixel) > 230 && qBlue(Pixel) > 230);
    if (Pgs)
    {
        R->Feed({3000, 0, pgs(true)});
        QVERIFY(R->Render(3000).isEmpty());
    }
    R->Flush();
    QCOMPARE(R->Render(1100).first().pixels_, L.pixels_);
    R->SetViewport({720, 576}, false);
    QCOMPARE(R->Render(1100).first().origin_, QPoint(80, 100));
}

void SubtitleTests::vobSub()
{
    auto Bytes = encode(AV_CODEC_ID_DVD_SUBTITLE);
    QVERIFY(!Bytes.isEmpty());
    QTemporaryDir Temp;
    auto Path = Temp.filePath("sample.idx");
    auto Idx = QByteArray("# VobSub index file, v7\nsize: 720x576\npalette: 000000, ffffff, 000000, ff0000, 000000, "
                          "000000, 000000, 000000, 000000, 000000, 000000, 000000, 000000, 000000, 000000, 000000\nid: "
                          "en, index: 0\ntimestamp: 00:00:01:000, filepos: 000000000\n");
    QVERIFY(save(Path, Idx));
    QByteArray Pack = QByteArray::fromHex("000001ba440004000401000003f8000001bd000080000020");
    qToBigEndian<quint16>(quint16(Bytes.size() + 4), Pack.data() + 18);
    Pack += Bytes;
    QVERIFY(save(Temp.filePath("sample.sub"), Pack.leftJustified(2048, char(0xff))));
    auto R = CreateSubtitleRenderer();
    auto Items = R->Discover(Temp.filePath("sample.mkv"), 5);
    QCOMPARE(Items.size(), 1);
    QVERIFY(Items.first().bitmap_);
    auto Manual = DiscoverSubtitleFile(Temp.filePath("sample.sub"), 6);
    QCOMPARE(Manual.size(), 1);
    QString Error;
    QVERIFY(R->Open({}, Manual.first(), Error));
    R->SetViewport({720, 576}, false);
    QCOMPARE(R->Render(1100).size(), 1);
    QVERIFY(R->Render(4000).isEmpty());
}

void SubtitleTests::assFailure_data()
{
    QTest::addColumn<bool>("previous");
    QTest::newRow("first-script") << false;
    QTest::newRow("replacement") << true;
}

void SubtitleTests::assFailure()
{
    QFETCH(bool, previous);
    const auto Reset = qScopeGuard([] { testing::failAssOpen = false; });
    auto R = CreateSubtitleRenderer();
    R->SetViewport({640, 360}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_ASS, header}, Error));
    auto Native = [&](qint64 T) {
        const auto L = R->Render(T);
        return !L.isEmpty() && red(L.first().pixels_);
    };
    if (previous)
    {
        R->Feed({0, 1000, "0,0,Default,,0,0,0,,First"});
        QTRY_VERIFY_WITH_TIMEOUT(Native(0), 5000);
    }
    testing::failAssOpen = true;
    R->Feed({1000, 4000, "1,0,Default,,0,0,0,,{\\move(10,50,410,50)}Second"});
    R->Render(1200);
    QTest::qWait(200);
    const auto Layers = R->Render(1200);
    int Wakes = 0;
    for (int I = 0; I < 30; ++I)
    {
        QTest::qWait(16);
        if (NextSubtitleChange(*R) == 1200)
        {
            ++Wakes;
            R->Render(1200);
        }
    }
    qInfo() << "paused redraws, fallback layers" << Wakes << Layers.size();
    QCOMPARE(Wakes, 0);
    QCOMPARE(Layers.size(), 1);
    QVERIFY(!red(Layers.first().pixels_));
    QCOMPARE(NextSubtitleChange(*R), 5000);
    testing::failAssOpen = false;
    R->SetViewport({960, 540}, false);
    QTRY_VERIFY_WITH_TIMEOUT(Native(1200), 5000);
}

void SubtitleTests::releaseDuringRead_data()
{
    QTest::addColumn<bool>("bitmapFile");
    QTest::newRow("srt") << false;
    QTest::newRow("sub") << true;
}

void SubtitleTests::releaseDuringRead()
{
    using namespace std::chrono_literals;
    QFETCH(bool, bitmapFile);
    QTemporaryDir Temp;
    const auto Path = Temp.filePath(bitmapFile ? "test.sub" : "test.srt");
    const auto Idx = Temp.filePath("test.idx");
    const QByteArray Index = "id: en, index: 0\ntimestamp: 00:00:01:000, filepos: 0\n";
    const auto Pack = QByteArray::fromHex("000001ba440004000401000003f8000001bd0006800000200002");
    QVERIFY(save(Path, bitmapFile ? Pack.leftJustified(2048, char(0xff)) : srt));
    SubtitleReads Reads;
    std::promise<void> Opened, Resume;
    auto Continue = Resume.get_future();
    auto Reader = std::async(std::launch::async, [&] {
        SubtitleReads::Scope Scope(Reads);
        // MSVC may recycle the std::async pool thread after this scope.
        const auto Reset = qScopeGuard([] { testing::beforeRead = {}; });
        testing::beforeRead = [&] {
            Opened.set_value();
            Continue.wait_for(5s);
        };
        return bitmapFile ? VobSub(Idx, Index, {}, false).packets_.isEmpty() : Read(Path).isEmpty();
    });
    const bool Started = Opened.get_future().wait_for(3s) == std::future_status::ready;
    auto Cancel = std::async(std::launch::async, [&] { Reads.CancelAndWait(); });
    const bool Early = Cancel.wait_for(120ms) == std::future_status::ready;
    Resume.set_value();
    Cancel.get();
    auto File = CreateFileW(Path.toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    const bool Stopped = Reader.get();
    QVERIFY(Started);
    QVERIFY(!Early);
    QVERIFY(File != INVALID_HANDLE_VALUE);
    QVERIFY(Stopped);
    SubtitleReads::Scope Scope(Reads);
    QVERIFY(Read(Path).isEmpty());
    QVERIFY(VobSub(Idx, Index, {}, false).packets_.isEmpty());
}

void SubtitleTests::blockedRead()
{
    using namespace std::chrono_literals;
    // Local kernel-backed stand-in for a network read that never delivers its next byte.
    const auto Name = (QStringLiteral("\\\\.\\pipe\\hc-subtitle-") + QUuid::createUuid().toString()).toStdWString();
    auto Writer = CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 64, 64, 0, nullptr);
    QVERIFY(Writer != INVALID_HANDLE_VALUE);
    const auto CloseWriter = qScopeGuard([&] { CloseHandle(Writer); });
    auto File = CreateFileW(Name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    QVERIFY(File != INVALID_HANDLE_VALUE);
    const auto CloseFile = qScopeGuard([&] { CloseHandle(File); });
    std::stop_source Stop;
    QByteArray Buffer(1, Qt::Uninitialized);
    DWORD Sent = 0;
    QVERIFY(WriteFile(Writer, "a", 1, &Sent, nullptr));
    QVERIFY(ReadOverlapped(File, 0, Buffer, Stop.get_token()));
    QCOMPARE(Buffer, "a");
    std::promise<void> Started;
    auto Reader = std::async(std::launch::async, [&] {
        Started.set_value();
        return ReadOverlapped(File, 0, Buffer, Stop.get_token());
    });
    Started.get_future().wait();
    const bool Blocked = Reader.wait_for(100ms) == std::future_status::timeout;
    Stop.request_stop();
    const bool Cancelled = Reader.wait_for(2s) == std::future_status::ready;
    if (!Cancelled)
        DisconnectNamedPipe(Writer);
    QVERIFY(Blocked);
    QVERIFY(Cancelled);
    QVERIFY(!Reader.get());
}

void SubtitleTests::brokenIndex_data()
{
    QTest::addColumn<bool>("longChain");
    QTest::newRow("attempts") << false;
    QTest::newRow("bytes") << true;
}

void SubtitleTests::brokenIndex()
{
    QFETCH(bool, longChain);
    QTemporaryDir Temp;
    const auto Idx = Temp.filePath("test.idx");
    const auto Pack = QByteArray::fromHex("000001ba440004000401000003f8000001bd0006800000200002");
    const auto Other = QByteArray::fromHex("000001ba440004000401000003f8000001bd0006800000210002");
    auto Data = Pack.leftJustified(2048, char(0xff));
    if (longChain)
        Data += Other.leftJustified(2048, char(0xff)).repeated(128);
    QVERIFY(save(Temp.filePath("test.sub"), Data));
    const QByteArray Bad = "timestamp: 00:00:01:000, filepos: 800\n";
    const auto Index = "id: en, index: 0\n" + Bad.repeated(longChain ? 513 : MaxCues + 1) +
                       "timestamp: 00:00:02:000, filepos: 0\n";
    int Calls = 0;
    testing::beforeRead = [&] { ++Calls; };
    const auto Reset = qScopeGuard([] { testing::beforeRead = {}; });
    const auto Result = VobSub(Idx, Index, {}, false);
    qInfo() << "pack reads" << Calls;
    QVERIFY(Calls <= (longChain ? 65536 : MaxCues));
    QVERIFY(Result.packets_.isEmpty());
}

void SubtitleTests::limits()
{
    QTemporaryDir Temp;
    auto Path = Temp.filePath("large.srt");
    QVERIFY(save(Path, srt.leftJustified(MaxBytes + 1, ' ')));
    QVERIFY(DiscoverSubtitleFile(Path, 1).isEmpty());
    QVERIFY(Parse("00:11:45,555 --> 00:00:00,000\nX", {}, {}).cues_.isEmpty());
    QVERIFY(Parse(QByteArray::fromHex("fffe110000"), {}, {}).cues_.isEmpty());
}

void SubtitleTests::speed()
{
    auto R = CreateSubtitleRenderer();
    R->SetViewport({1920, 1080}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_SUBRIP}, Error));
    for (int I = 0; I < 201; ++I)
        R->Feed({I * 1000, 1000, "해가 지면 골짜기부터 어두워집니다. " + QByteArray::number(I)});
    QVERIFY(!R->Render(0).isEmpty());
    QElapsedTimer Timer;
    Timer.start();
    for (int I = 1; I <= 200; ++I)
        QVERIFY(!R->Render(I * 1000).isEmpty());
    const double Ms = Timer.nsecsElapsed() / 2e8;
    qInfo() << "1080p ms per new cue" << Ms;
    QVERIFY(Ms < 5);
}

void SubtitleTests::fuzz()
{
    QRandomGenerator G(20261226);
    QElapsedTimer Timer;
    Timer.start();
    int Count = 0;
    const QList<QByteArray> Seeds = {srt, smi, ass, "WEBVTT\n00:01.400 --> 00:02.500\nHello\n"};
    do
    {
        auto Bytes = Seeds.at(G.bounded(int(Seeds.size())));
        for (int I = 0; I < 8; ++I)
            Bytes[G.bounded(int(Bytes.size()))] = char(G.generate());
        Bytes.truncate(G.bounded(int(Bytes.size() + 1)));
        auto Parsed = Parse(Bytes, {}, {});
        for (auto &C : Parsed.cues_)
            QVERIFY(C.start_ >= 0 && C.end_ > C.start_);
        ++Count;
    } while (Timer.elapsed() < 30000);
    qInfo() << "mutated inputs" << Count;
}

void SubtitleTests::realtime()
{
    auto R = CreateSubtitleRenderer();
    R->SetViewport({1920, 1080}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_ASS, header}, Error));
    constexpr int Count = 200;
    constexpr int Start = 600;
    int Fed = 0, Boundaries = 0, Late = 0, Wrong = 0, Seen = 0;
    qint64 MaxUs = 0;
    FrameClock Clock;
    for (int I = 0; I < (Start + 100 * Count) * 60 / 1000; ++I)
    {
        const auto Time = I * 1000 / 60;
        Clock.Wait(I);
        while (Fed < Count && Start + Fed * 100 <= Time + 3000)
        {
            const int X = 50 + 80 * (Fed % 5);
            const QByteArray Tag = QByteArray("{\\an7\\pos(") + QByteArray::number(X) + ",45)";
            const auto Order = QByteArray::number(Fed * 2);
            // Send the upper layer first. A correct composite changes only the ink at the overlap.
            if (Fed % 5 == 2)
                R->Feed({Start + Fed * 100 + 50, 50, Order + ",1,Default,,0,0,0,," + Tag + "\\1c&H00FF00&}Hi"});
            R->Feed({Start + Fed * 100, 100, QByteArray::number(Fed * 2 + 1) + ",0,Default,,0,0,0,," + Tag + "}Hi"});
            ++Fed;
        }
        QElapsedTimer Watch;
        Watch.start();
        const auto Layers = R->Render(Time);
        MaxUs = qMax(MaxUs, Watch.nsecsElapsed() / 1000);
        if (Time < Start)
        {
            QVERIFY(Layers.isEmpty());
            continue;
        }
        const int CueIndex = (Time - Start) / 100;
        const int Phase = (Time - Start) % 100;
        const bool Overlap = CueIndex % 5 == 2 && Phase >= 50;
        const bool Edge = Phase == 0 || (Overlap && Phase == 50);
        Boundaries += Edge;
        bool Correct = false;
        if (Layers.size() == 1)
        {
            const auto &L = Layers.first();
            auto Wanted = (50 + 80 * (CueIndex % 5)) * 3;
            if (qAbs(L.origin_.x() - Wanted) < 24 && L.origin_.y() < 210)
            {
                const auto &Img = L.pixels_;
                int Red = 0, Green = 0;
                for (int Y = 0; Y < Img.height(); Y += 4)
                    for (int X = 0; X < Img.width(); X += 4)
                    {
                        auto Pixel = Img.pixel(X, Y);
                        Red += qRed(Pixel) > 210 && qGreen(Pixel) < 40 && qAlpha(Pixel) > 210;
                        Green += qGreen(Pixel) > 210 && qRed(Pixel) < 40 && qAlpha(Pixel) > 210;
                    }
                Correct = Overlap ? Green > Red : Red > Green;
            }
        }
        if (!Correct && Wrong + Late < 4)
        {
            qInfo() << "mismatch at" << Time << "next" << NextSubtitleChange(*R) << "layers" << Layers.size();
            if (!Layers.isEmpty())
                qInfo() << "origin/size/red" << Layers.first().origin_ << Layers.first().pixels_.size()
                        << red(Layers.first().pixels_);
        }
        if (Correct)
            ++Seen;
        else if (Edge)
            ++Late;
        else
            ++Wrong;
    }
    auto Stats = PainterStats(*R);
    qInfo() << "60Hz / 1080p: correct frames, boundaries, late, other misses, fallback, opens, max Render us" << Seen
            << Boundaries << Late << Wrong << Stats.fallbacks_ << Stats.opens_ << MaxUs;
    qInfo() << "host stalls, max scheduling delay us, total graph open us" << Clock.stalls_ << Clock.maxLateUs_
            << Stats.openUs_;
    qInfo() << "max open, max paint us" << Stats.maxOpenUs_ << Stats.maxFrameUs_;
    QCOMPARE(Boundaries, 240);
    QCOMPARE(Stats.fallbacks_, 0);
    QVERIFY(Stats.opens_ > 1 && Stats.opens_ < 20);
    QVERIFY(Late * 100 <= Boundaries);
    QCOMPARE(Wrong, 0);
}

void SubtitleTests::motion60()
{
    auto R = CreateSubtitleRenderer();
    R->SetViewport({1920, 1080}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_ASS, header}, Error));
    R->Feed({500, 1500, "0,0,Default,,0,0,0,,{\\an7\\move(20,50,470,50)\\fad(50,50)\\t(\\bord2)\\kf150}A"});
    int Missing = 0, MaxError = 0;
    FrameClock Clock;
    for (int I = 0; I < 120; ++I)
    {
        Clock.Wait(I);
        auto T = I * 1000 / 60;
        auto Frame = R->Render(T);
        if (T < 550 || T >= 1950)
            continue;
        if (Frame.isEmpty())
        {
            ++Missing;
            continue;
        }
        const int Target = 60 + qRound((T - 500) * .9);
        MaxError = qMax(MaxError, qAbs(Frame.first().origin_.x() - Target));
    }
    qInfo() << "60Hz animation: missing, max x error px (15px/frame)" << Missing << MaxError;
    qInfo() << "animation host stalls, max scheduling delay us" << Clock.stalls_ << Clock.maxLateUs_;
    const auto Stats = PainterStats(*R);
    qInfo() << "animation max open, max paint us" << Stats.maxOpenUs_ << Stats.maxFrameUs_;
    QCOMPARE(Missing, 0);
    QVERIFY(MaxError <= 16);
    QCOMPARE(PainterStats(*R).fallbacks_, 0);
    QVERIFY(Animated("{\\ko8}test"));
    QVERIFY(Animated("{\\K20}test"));
}

void SubtitleTests::openTime_data()
{
    QTest::addColumn<bool>("fonts");
    QTest::newRow("no fonts") << false;
    QTest::newRow("20 MiB") << true;
}

void SubtitleTests::openTime()
{
    QFETCH(bool, fonts);
    SubtitleStream Stream{AV_CODEC_ID_ASS, header};
    if (fonts)
    {
        QFile Font(qEnvironmentVariable("SystemRoot") + "/Fonts/arial.ttf");
        QVERIFY(Font.open(QIODevice::ReadOnly));
        const auto Bytes = Font.readAll();
        QVERIFY(Bytes.size() < 20 * 1024 * 1024 && !Bytes.isEmpty());
        // A valid face padded to the requested attachment size. This also exercises a single font > 16 MiB.
        Stream.fonts_.append({"test.ttf", Bytes.leftJustified(20 * 1024 * 1024, '\0')});
    }
    QList<qint64> GraphUs, FirstUs;
    for (int I = 0; I < 3; ++I)
    {
        auto R = CreateSubtitleRenderer();
        R->SetViewport({1920, 1080}, false);
        QString Error;
        QElapsedTimer T;
        T.start();
        QVERIFY(R->OpenEmbedded({}, {}, Stream, Error));
        R->Feed({0, 1000, "0,0,Default,,0,0,0,,{\\pos(50,50)}A"});
        bool Ready = false;
        while (!Ready && T.elapsed() < 5000)
        {
            auto Layers = R->Render(100);
            if (!Layers.isEmpty() && red(Layers.first().pixels_))
                Ready = true;
            if (!Ready && T.elapsed() < 150)
                QVERIFY(Layers.isEmpty());
            if (!Ready)
                QThread::msleep(1);
        }
        QVERIFY(Ready);
        FirstUs += T.nsecsElapsed() / 1000;
        auto Stats = PainterStats(*R);
        QCOMPARE(Stats.opens_, 1);
        GraphUs += Stats.openUs_;
    }
    qInfo() << "graph open us" << GraphUs << "first native us" << FirstUs;
}

void SubtitleTests::graphWindow()
{
    auto R = CreateSubtitleRenderer();
    R->SetViewport({640, 360}, false);
    QString Error;
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_ASS, header}, Error));
    R->Feed({0, 1000, "0,0,Default,,0,0,0,,{\\pos(50,50)}A"});
    R->Feed({300000, 1000, "1,0,Default,,0,0,0,,{\\pos(400,50)}B"});
    const auto Ready = [&](qint64 Time, int X) {
        const auto Layers = R->Render(Time);
        return Layers.size() == 1 && red(Layers.first().pixels_) && qAbs(Layers.first().origin_.x() - X) < 10;
    };
    QTRY_VERIFY_WITH_TIMEOUT(Ready(200, 50), 5000);
    const auto Initial = PainterStats(*R).fallbacks_;
    QVERIFY(R->Render(2000).isEmpty());
    // This interval is outside the previous graph. Never flash a centered text cue while switching.
    const auto First = R->Render(300200);
    QVERIFY(First.isEmpty() || red(First.first().pixels_));
    QTRY_VERIFY_WITH_TIMEOUT(Ready(300200, 400), 5000);
    QCOMPARE(PainterStats(*R).fallbacks_, Initial);
    QCOMPARE(PainterStats(*R).opens_, 2);
    R->Flush();
    QTRY_VERIFY_WITH_TIMEOUT(Ready(250, 50), 5000);
}

void SubtitleTests::cacheSeek()
{
    // One 8x4 indexed PGS picture costs 32 bytes plus a 1024-byte palette.
    auto R = WithCacheBudget(3 * 1056);
    QString Error;
    R->SetViewport({720, 576}, false);
    QVERIFY(R->OpenEmbedded({}, {}, {AV_CODEC_ID_HDMV_PGS_SUBTITLE, {}, {720, 576}}, Error));
    for (int T : {50000, 70000, 90000})
        R->Feed({T, 1500, pgs()});
    QCOMPARE(R->Render(90200).size(), 1);
    R->Flush();
    R->Feed({0, 1500, pgs()});
    QCOMPARE(R->Render(100).size(), 1);
    QCOMPARE(R->Render(90200).size(), 1);
    QVERIFY(R->Render(50200).isEmpty());
    QCOMPARE(R->Render(70200).size(), 1);
}

void SubtitleTests::staleDirectories()
{
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Old = QDateTime::currentDateTimeUtc().addDays(-2);
    for (auto Name : {"hc-ass-ABC123", "hc-ass-live12", "hc-ass-fresh1", "hc-ass-user12", "hc-ass-unknown"})
    {
        QDir Dir(Root.filePath(Name));
        QVERIFY(QDir().mkpath(Dir.filePath("fonts")));
        QVERIFY(save(Dir.filePath("track.ass"), ass));
        QVERIFY(save(Dir.filePath("fonts/font1.ttf"), "fixture"));
        if (QByteArray(Name) == "hc-ass-user12")
            continue;
        QFile Marker(Dir.filePath(".hc-owner"));
        QVERIFY(Marker.open(QIODevice::WriteOnly));
        Marker.write("HyperCommander subtitle renderer v1\n");
        QVERIFY(Marker.flush());
        if (QByteArray(Name) != "hc-ass-fresh1")
            QVERIFY(Marker.setFileTime(Old, QFileDevice::FileModificationTime));
    }
    QLockFile Live(Root.filePath("hc-ass-live12/.hc-active"));
    QVERIFY(Live.tryLock());
    CleanAssDirectories(Root.path());
    QVERIFY(!QFileInfo::exists(Root.filePath("hc-ass-ABC123")));
    for (auto Name : {"hc-ass-live12", "hc-ass-fresh1", "hc-ass-user12", "hc-ass-unknown"})
        QVERIFY(QFileInfo::exists(Root.filePath(QString(Name) + "/track.ass")));
    Live.unlock();
    CleanAssDirectories(Root.path());
    QVERIFY(!QFileInfo::exists(Root.filePath("hc-ass-live12")));
}

void SubtitleTests::independentReads()
{
    QTemporaryDir Temp;
    QVERIFY(save(Temp.filePath("sample.en.srt"), srt));
    auto Media = Temp.filePath("sample.mkv");
    auto Open = [Media] {
        auto R = CreateSubtitleRenderer();
        auto Tracks = R->Discover(Media, 5);
        QString Error;
        if (Tracks.size() != 1 || !R->Open(Media, Tracks.first(), Error))
            return std::unique_ptr<ISubtitleRenderer>{};
        return R;
    };
    std::vector<std::future<std::unique_ptr<ISubtitleRenderer>>> Reads;
    for (int I = 0; I < 12; ++I)
        Reads.push_back(std::async(std::launch::async, Open));
    auto Selected = Reads.front().get();
    QVERIFY(Selected);
    Selected->SetViewport({640, 360}, false);
    QCOMPARE(Selected->Render(1100).size(), 1);
    for (int I = 1; I < 12; ++I)
        QVERIFY(Reads[I].get() != nullptr);
}

QTEST_MAIN(SubtitleTests)
