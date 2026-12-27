#include "stdafx.h"
#include "UniqueLibs/media/mediaDialog.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QtTest>
#include <QApplication>
#include <QComboBox>
#include <QPushButton>
#include <QStringConverter>
#include <QTableWidget>
#include <QTabBar>
#include <Windows.h>

using namespace hc::media;
namespace
{
QByteArray Samples(int Count)
{
    QByteArray Bytes;
    QDataStream Out(&Bytes, QIODevice::WriteOnly);
    Out.setByteOrder(QDataStream::LittleEndian);
    for (int I = 0; I < Count; ++I)
        Out << qint16((I * 713) % 60001 - 30000);
    return Bytes;
}
bool WriteWav(const QString &Path, const QByteArray &Bytes)
{
    QFile F(Path);
    if (!F.open(QIODevice::WriteOnly))
        return false;
    QDataStream Out(&F);
    Out.setByteOrder(QDataStream::LittleEndian);
    F.write("RIFF", 4);
    Out << quint32(36 + Bytes.size());
    F.write("WAVEfmt ", 8);
    Out << quint32(16) << quint16(1) << quint16(1) << quint32(44100) << quint32(88200) << quint16(2) << quint16(16);
    F.write("data", 4);
    Out << quint32(Bytes.size());
    return F.write(Bytes) == Bytes.size();
}
QString Convert(Output P, const QString &Target)
{
    QString Error;
    auto Engine = OpenConversion(P, Target, Error);
    if (!Engine)
        return Error;
    bool Done = false;
    qint64 Time = 0;
    while (!Done)
        if (!Engine->Advance(Done, Time, Error))
            return Error;
    return {};
}
} // namespace
class MediaTests final : public QObject
{
    Q_OBJECT
  private slots:
    void encoders()
    {
        QString Error;
        QVERIFY2(LoadRuntime(Error), qPrintable(Error));
        const auto Filter = GetModuleHandleW(L"avfilter-12.dll");
        QVERIFY(Filter);
        wchar_t Path[32768]{};
        QVERIFY(GetModuleFileNameW(Filter, Path, DWORD(std::size(Path))));
        QCOMPARE(QFileInfo(QString::fromWCharArray(Path)).canonicalFilePath(),
            QFileInfo(QCoreApplication::applicationDirPath() + "/Libs/ffmpeg/avfilter-12.dll").canonicalFilePath());
        const auto Values = Encoders("aac");
        QVERIFY(std::any_of(Values.begin(), Values.end(), [](const auto &E) { return E.name_ == "aac"; }));
        QVERIFY(!Encoders("flac").empty());
        QVERIFY(Encoders("missing-hc-codec").empty());
        QVERIFY(InputExtensions().contains("tak"));
    }
    void cueEncodings_data()
    {
        QTest::addColumn<int>("Encoding");
        QTest::addColumn<bool>("Bom");
        QTest::newRow("ANSI") << int(QStringConverter::System) << false;
        QTest::newRow("UTF-8") << int(QStringConverter::Utf8) << false;
        QTest::newRow("UTF-8-BOM") << int(QStringConverter::Utf8) << true;
        QTest::newRow("UTF-16LE") << int(QStringConverter::Utf16LE) << false;
        QTest::newRow("UTF-16LE-BOM") << int(QStringConverter::Utf16LE) << true;
        QTest::newRow("UTF-16BE") << int(QStringConverter::Utf16BE) << false;
        QTest::newRow("UTF-16BE-BOM") << int(QStringConverter::Utf16BE) << true;
        QTest::newRow("UTF-32LE-BOM") << int(QStringConverter::Utf32LE) << true;
        QTest::newRow("UTF-32BE-BOM") << int(QStringConverter::Utf32BE) << true;
    }
    void cueEncodings()
    {
        QFETCH(int, Encoding);
        QFETCH(bool, Bom);
        QString Name = QStringLiteral("음반");
        if (Encoding == QStringConverter::System)
        {
            Name.clear();
            const QStringList Samples{QStringLiteral("음반"), QStringLiteral("Été"), QStringLiteral("日本語"),
                                      QStringLiteral("中文"), QStringLiteral("Альбом")};
            for (const auto& Sample : Samples)
            {
                const auto Local = Sample.toLocal8Bit();
                if (Local != Sample.toUtf8() && Sample == QString::fromLocal8Bit(Local)) { Name = Sample; break; }
            }
            if (Name.isEmpty()) QSKIP("No distinct ANSI sample for this system code page");
        }
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Sheet = Dir.filePath("album.cue");
        QFile File(Sheet);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QStringEncoder Encode(static_cast<QStringConverter::Encoding>(Encoding),
                              Bom ? QStringConverter::Flag::WriteBom : QStringConverter::Flag::Default);
        const auto Contents = QStringLiteral("\r\nTITLE \"%1\"\r\nFILE \"%1.wav\" WAVE\r\n"
                                             " TRACK 01 AUDIO\r\n TITLE \"%1 01\"\r\n INDEX 01 00:00:00\r\n").arg(Name);
        const QByteArray Data = Encoding == QStringConverter::System ? Contents.toLocal8Bit() : QByteArray(Encode(Contents));
        QCOMPARE(File.write(Data), Data.size());
        File.close();
        std::vector<CueTrack> Tracks;
        QString Error;
        QVERIFY2(ReadCue(Sheet, Tracks, Error, CueFilePaths::WithinSheetDirectory), qPrintable(Error));
        QCOMPARE(Tracks.size(), size_t(1));
        QCOMPARE(Tracks.front().source_, Dir.filePath(Name + ".wav"));
        QCOMPARE(Tracks.front().album_, Name);
        QCOMPARE(Tracks.front().title_, Name + " 01");
    }
    void cueRoundTrip()
    {
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Bytes = Samples(44100);
        const auto Wav = Dir.filePath("source.wav"), Cue = Dir.filePath("album.cue");
        QVERIFY(WriteWav(Wav, Bytes));
        QFile C(Cue);
        QVERIFY(C.open(QIODevice::WriteOnly));
        C.write(
            "PERFORMER \"Artist\"\nTITLE \"Album\"\nFILE \"source.wav\" WAVE\n TRACK 01 AUDIO\n  TITLE \"First\"\n  INDEX 01 "
            "00:00:00\n TRACK 02 AUDIO\n  TITLE \"Second\"\n  INDEX 01 00:00:17\n TRACK 03 AUDIO\n  INDEX 01 00:00:41\n");
        C.close();
        std::vector<CueTrack> Tracks;
        QString Error;
        QVERIFY2(ReadCue(Cue, Tracks, Error), qPrintable(Error));
        QCOMPARE(Tracks.size(), size_t(3));
        QVERIFY2(ReadCue(Cue, Tracks, Error, CueFilePaths::WithinSheetDirectory), qPrintable(Error));
        QCOMPARE(Tracks.front().source_, Wav);
        MediaDialog Dialog({Cue}, nullptr);
        auto *Table = Dialog.findChild<QTableWidget *>();
        QVERIFY(Table);
        QTRY_COMPARE(Table->rowCount(), 3);
        Table->item(0, 0)->setCheckState(Qt::Unchecked);
        Table->item(2, 0)->setCheckState(Qt::Unchecked);
        Table->item(1, 1)->setText("Edited");
        for (auto *Button : Dialog.findChildren<QPushButton *>())
            if (Button->text() == "변환 시작")
                Button->click();
        auto Plans = Dialog.TakeOutputs();
        QCOMPARE(Plans.size(), size_t(1));
        auto &P = Plans.front();
        QCOMPARE(P.beginCd_, 17);
        QCOMPARE(P.endCd_, 41);
        QCOMPARE(P.tags_["album"], "Album");
        QCOMPARE(P.tags_["title"], "Edited");
        Error = Convert(P, P.destination_);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        Input In;
        QVERIFY(Probe(P.destination_, In, Error));
        QCOMPARE(In.tags_.value("title"), "Edited");
        Output Back;
        Back.source_ = P.destination_;
        Back.format_ = "wav";
        Back.streams_ = In.streams_;
        Back.streams_[0].method_ = Method::Encode;
        Back.streams_[0].encoder_ = "pcm_s16le";
        const auto Result = Dir.filePath("roundtrip.wav");
        Error = Convert(Back, Result);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        QFile Out(Result);
        QVERIFY(Out.open(QIODevice::ReadOnly));
        const auto Data = Out.readAll();
        const auto At = Data.indexOf("data");
        QVERIFY(At > 0);
        QCOMPARE(Data.mid(At + 8), Bytes.mid(17 * 588 * 2, (41 - 17) * 588 * 2));
    }
    void streams()
    {
        QTemporaryDir Dir;
        auto Wav = Dir.filePath("sound.wav");
        QVERIFY(WriteWav(Wav, Samples(44100)));
        QFile Srt(Dir.filePath("text.srt"));
        QVERIFY(Srt.open(QIODevice::WriteOnly));
        Srt.write("1\r\n00:00:00,000 --> 00:00:00,600\r\nHello\r\n");
        Srt.close();
        QString Error;
        Input Sound, Text;
        QVERIFY(Probe(Wav, Sound, Error));
        QVERIFY(Probe(Srt.fileName(), Text, Error));
        Output P;
        P.kind_ = Kind::Video;
        P.source_ = Wav;
        P.format_ = "matroska";
        P.streams_ = Sound.streams_;
        P.streams_[0].method_ = Method::Encode;
        P.streams_[0].encoder_ = "aac";
        P.streams_[0].language_ = "eng";
        P.streams_[0].default_ = true;
        auto Sub = Text.streams_[0];
        Sub.language_ = "kor";
        Sub.default_ = true;
        P.streams_.push_back(Sub);
        auto Commentary = Sound.streams_.front();
        Commentary.path_ = Dir.filePath("commentary.wav");
        QVERIFY(QFile::copy(Wav, Commentary.path_));
        Commentary.language_ = "jpn";
        Commentary.default_ = false;
        P.streams_.push_back(Commentary);
        auto Secondary = Sub;
        Secondary.path_ = Dir.filePath("secondary.srt");
        QVERIFY(QFile::copy(Srt.fileName(), Secondary.path_));
        Secondary.language_ = "eng";
        Secondary.default_ = false;
        P.streams_.push_back(Secondary);
        auto Mkv = Dir.filePath("mux.mkv");
        Error = Convert(P, Mkv);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        Input Mux;
        QVERIFY(Probe(Mkv, Mux, Error));
        QCOMPARE(Mux.streams_.size(), size_t(4));
        QCOMPARE(Mux.streams_[2].language_, "jpn");
        QCOMPARE(Mux.streams_[3].language_, "eng");
        QVERIFY(!Mux.streams_[2].default_ && !Mux.streams_[3].default_);
        QCOMPARE(Mux.streams_[0].codec_, "aac");
        QCOMPARE(Mux.streams_[1].language_, "kor");
        QVERIFY(Mux.streams_[0].default_ && Mux.streams_[1].default_);
        P.format_ = "srt";
        P.streams_ = {Mux.streams_[1]};
        Error = Convert(P, Dir.filePath("out.srt"));
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        QFile Captions(Dir.filePath("out.srt"));
        QVERIFY(Captions.open(QIODevice::ReadOnly));
        QVERIFY(Captions.readAll().contains("Hello"));
        P.format_ = "ass";
        P.streams_[0].method_ = Method::Encode;
        P.streams_[0].encoder_ = "ass";
        Error = Convert(P, Dir.filePath("out.ass"));
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
    }
    void fixtureConversions()
    {
        const auto Root = qEnvironmentVariable("HC_MEDIA_FIXTURES");
        if (Root.isEmpty())
            QSKIP("Set HC_MEDIA_FIXTURES to run FATE and generated media fixtures");
        QTemporaryDir Dir;
        QString Error;
        QDir Fixtures(Root);
        for (const auto &Ext : {"ape", "tak"})
        {
            Input In;
            QVERIFY2(Probe(Fixtures.filePath(QString("disc.") + Ext), In, Error), qPrintable(Error));
            Output P;
            P.source_ = In.path_;
            P.format_ = "flac";
            P.endCd_ = 40;
            P.streams_ = {In.streams_.front()};
            P.streams_[0].method_ = Method::Encode;
            P.streams_[0].encoder_ = "flac";
            const auto Target = Dir.filePath(QString(Ext) + ".flac");
            Error = Convert(P, Target);
            QVERIFY2(Error.isEmpty(), qPrintable(Error));
            Input Written;
            QVERIFY(Probe(Target, Written, Error));
            QCOMPARE(Written.streams_.front().codec_, "flac");
            QVERIFY(std::abs(Written.durationUs_ - 533333) < 50);
        }
        Input In;
        QVERIFY2(Probe(Fixtures.filePath("song.mp3"), In, Error), qPrintable(Error));
        Output P;
        P.source_ = In.path_;
        P.streams_ = {In.streams_.front()};
        P.streams_[0].method_ = Method::Encode;
        P.streams_[0].encoder_ = "auto:aac";
        P.format_ = "adts";
        const auto Aac = Dir.filePath("sound.aac");
        Error = Convert(P, Aac);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        QVERIFY(Probe(Aac, In, Error));
        QCOMPARE(In.streams_.front().codec_, "aac");
        P.source_ = Aac;
        P.streams_ = In.streams_;
        P.streams_[0].method_ = Method::Encode;
        P.streams_[0].encoder_ = "flac";
        P.format_ = "flac";
        Error = Convert(P, Dir.filePath("decoded.flac"));
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        QVERIFY(Probe(Fixtures.filePath("clip.avi"), In, Error));
        P.source_ = In.path_;
        P.kind_ = Kind::Video;
        P.format_ = "matroska";
        P.streams_ = In.streams_;
        const auto Mkv = Dir.filePath("clip.mkv");
        Error = Convert(P, Mkv);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        Input Remux;
        QVERIFY(Probe(Mkv, Remux, Error));
        QCOMPARE(Remux.streams_.size(), In.streams_.size());
        for (size_t I = 0; I < Remux.streams_.size(); ++I)
            QCOMPARE(Remux.streams_[I].codec_, In.streams_[I].codec_);
        P.streams_[0].method_ = Method::Encode;
        P.streams_[0].encoder_ = "mpeg4";
        Error = Convert(P, Dir.filePath("encoded.mkv"));
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
    }
    void mixedBatchSettings()
    {
        QTemporaryDir Dir;
        auto First = Dir.filePath("first.wav"), Second = Dir.filePath("second.wav"), Picture = Dir.filePath("picture.bmp");
        QVERIFY(WriteWav(First, Samples(44100)));
        QVERIFY(WriteWav(Second, Samples(22050)));
        QImage Image(20, 20, QImage::Format_RGB32);
        Image.fill(Qt::yellow);
        QVERIFY(Image.save(Picture));
        QFile Video(Dir.filePath("clip.y4m"));
        QVERIFY(Video.open(QIODevice::WriteOnly));
        Video.write("YUV4MPEG2 W2 H2 F25:1 Ip A1:1 C420jpeg\nFRAME\n");
        Video.write(QByteArray(6, char(128)));
        Video.close();
        MediaDialog Dialog({First, Second, Picture, Video.fileName()}, nullptr);
        Dialog.show();
        auto *Sources = Dialog.findChild<QComboBox *>("hc.media.inputs");
        auto *Format = Dialog.findChild<QComboBox *>("hc.media.format");
        QVERIFY(Sources && Format);
        auto *Tabs = Dialog.findChild<QTabBar *>();
        QVERIFY(Tabs);
        QTRY_COMPARE(Tabs->currentIndex(), 1);
        QCOMPARE(Sources->count(), 2);
        QCOMPARE(Sources->itemData(0).toString(), First);
        QCOMPARE(Sources->itemData(1).toString(), Second);
        Tabs->setCurrentIndex(2);
        QCOMPARE(Sources->count(), 1);
        QCOMPARE(Sources->currentData().toString(), Picture);
        Tabs->setCurrentIndex(0);
        QCOMPARE(Sources->count(), 1);
        QCOMPARE(Sources->currentData().toString(), Video.fileName());
        Tabs->setCurrentIndex(1);
        QCOMPARE(Format->currentData().toString(), "flac");
        Sources->setCurrentIndex(1);
        Format->setCurrentIndex(Format->findData("adts"));
        Sources->setCurrentIndex(0);
        QCOMPARE(Format->currentData().toString(), "flac");
        for (auto *Button : Dialog.findChildren<QPushButton *>())
            if (Button->text() == "변환 시작")
                Button->click();
        const auto Plans = Dialog.TakeOutputs();
        QCOMPARE(Plans.size(), size_t(2));
        QCOMPARE(Plans[0].format_, "flac");
        QCOMPARE(Plans[1].format_, "adts");
    }
    void images()
    {
        QTemporaryDir Dir;
        QImage Pixels(23, 41, QImage::Format_ARGB32);
        Pixels.fill(Qt::green);
        Output P;
        P.kind_ = Kind::Image;
        P.source_ = Dir.filePath("source.bmp");
        QVERIFY(Pixels.save(P.source_));
        const auto Dest = Dir.filePath("result.png");
        P.format_ = "png";
        auto Error = Convert(P, Dest);
        QVERIFY2(Error.isEmpty(), qPrintable(Error));
        QImage Result(Dest);
        QCOMPARE(Result.size(), Pixels.size());
        QCOMPARE(Result.pixelColor(2, 3), QColor(Qt::green));
    }
};
QTEST_MAIN(MediaTests)
#include "tstMediaConverter.moc"
