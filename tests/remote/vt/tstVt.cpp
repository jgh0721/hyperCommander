#include "stdafx.h"

/// 공통 라이브러리
#include <commonLibs/terminal/terminal.hpp>

/// 플랫폼/프레임워크 헤더파일
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>

using namespace hc::terminal;

class VtTest : public QObject
{
    Q_OBJECT
private slots:
    void unit()
    {
        Terminal T({16, 4}, 3);
        T.Refresh();
        T.Feed("\x1b[1;4;7;38;5;196;48;2;13;17;19m한글😀é\x1b[0m");
        QVERIFY(T.Refresh().contains(0));
        QVERIFY(T.Refresh().isEmpty());
        QCOMPARE(T.Caret().position, QPoint(7, 0));
        auto C = T.Row(0).first();
        QCOMPARE(C.foreground.index, 196);
        QCOMPARE(C.background.rgb, 0x0d1113u);
        QVERIFY(C.bold && C.underline && C.inverse);
        QCOMPARE(C.width, 2);
        QCOMPARE(T.Row(0)[1].width, 0);
        QCOMPARE(T.Row(0)[6].text, QStringLiteral("é"));
        QVERIFY(T.Select({3, 0}, {0, 0}));
        QCOMPARE(T.Copy(), QStringLiteral("한글"));
        QVERIFY(T.Find(QStringLiteral("글")));
        QCOMPARE(T.Copy(), QStringLiteral("글"));
        T.Feed("\x1b[?1049h");
        QVERIFY(T.Alternate());
        T.Feed("\x1b[?1049l");
        QVERIFY(!T.Alternate());
        T.Feed("\x1b]8;;https://example.org\aX\x1b]8;;\a");
        T.Refresh();
        QVERIFY(T.Row(0)[7].link);
        QString Title, Clip;
        int Bells = 0, Requests = 0;
        T.titleChanged = [&](const QString& Text) { Title = Text; };
        T.bell = [&] { ++Bells; };
        T.clipboardWrite = [&](const QString& Text) { ++Requests; Clip = Text; return false; };
        T.Feed("\a\x1b]52;c;aGk=\a\x1b]52;c;?\a\x1b]2;abc\u202e");
        T.Feed(QByteArray(200, 'x') + "\a");
        QCOMPARE(Title, "abc" + QString(125, 'x'));
        QCOMPARE(Bells, 1);
        QCOMPARE(Clip, "hi");
        QCOMPARE(Requests, 1);
        QVERIFY(!T.TakeReplies().contains("aGk="));
        T.Feed("\x1b[6n");
        QVERIFY(T.TakeReplies().endsWith('R'));
        QCOMPARE(T.Key(Qt::Key_Up), "\x1b[A");
        QCOMPARE(T.Key(Qt::Key_C, Qt::ControlModifier), QByteArray(1, 3));
        T.Feed("\x1b[?1000h\x1b[?1006h\x1b[?2004h");
        QVERIFY(T.MouseTracking());
        QCOMPARE(T.Mouse(MouseAction::Press, Button::Left, {9, 17}), "\x1b[<0;2;2M");
        QVERIFY(T.NeedsConfirmation("one\ntwo"));
        QVERIFY(!T.NeedsConfirmation("one"));
        QCOMPARE(T.Paste("one"), "\x1b[200~one\x1b[201~");
        T.Feed("\r\nold\r\n1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7");
        T.Scroll(-100);
        T.Refresh();
        QCOMPARE(T.History(), 3);
        QVERIFY(!T.Find("old"));
        T.Bottom();
        QVERIFY(T.Resize({32, 5}));
        T.Refresh();
        QCOMPARE(T.Row(0).size(), 32);
        Terminal Legacy({10, 3}, 10, 949);
        const auto Bytes = Legacy.Encode(QStringLiteral("한글"));
        QCOMPARE(Bytes.toHex(), "c7d1b1db");
        for (char B : Bytes) Legacy.Feed(QByteArray(1, B));
        Legacy.Refresh();
        QCOMPARE(Legacy.Row(0)[2].text, QStringLiteral("글"));
    }

    // The status line of tmux and the color themes of vim erase in a color.
    void erased()
    {
        Terminal T({12, 3}, 3);
        T.Refresh();
        T.Feed("\x1b[42mab\x1b[K\x1b[0m\r\n\x1b[48;2;1;2;3m\x1b[2K\x1b[0m\r\nplain");
        T.Refresh();
        for (const auto& C : T.Row(0)) QCOMPARE(C.background.index, 2);
        for (const auto& C : T.Row(1)) { QCOMPARE(C.background.index, -2); QCOMPARE(C.background.rgb, 0x010203u); }
        for (const auto& C : T.Row(2)) QCOMPARE(C.background.index, -1);
        // Only the color stays: the row is empty text.
        T.Feed("\x1b[2;1H\x1b[0m\x1b[2K");
        T.Refresh();
        for (const auto& C : T.Row(1)) QCOMPARE(C.background.index, -1);
    }

    void loop()
    {
        const QByteArray Sample = "\x1b[31m한글\x1b[0m😀\r\n\x1b[?1049h\x1b[2Jvim\x1b[?1049l\x1b[2;3Htext";
        QByteArray Log;
        for (int I = 0; I < Sample.size(); I += 3)
            Log += QJsonDocument(QJsonArray{I * 1000, QString::fromLatin1(Sample.mid(I, 3).toBase64())}).toJson(QJsonDocument::Compact) + '\n';
        replay(Log);
        auto Folder = qEnvironmentVariable("HC_VT_RECORDINGS");
        if (!Folder.isEmpty()) {
            for (auto Name : {"vim", "top", "tmux"}) {
                QFile Input(Folder + "/" + Name + ".jsonl");
                QVERIFY(Input.open(QIODevice::ReadOnly));
                replay(Input.readAll());
            }
        }
        Terminal T;
        T.Feed(QByteArray(2 * 1024 * 1024, 'x'));
        T.Feed("\x1b[999999999999999999999;?z\x1b[Hok");
        T.Refresh();
        QCOMPARE(T.Row(0)[0].text, "o");
    }

private:
    void replay(const QByteArray& Log)
    {
        Terminal Whole, Pieces;
        QByteArray Buffer;
        qint64 Last = -1;
        for (auto Line : Log.split('\n')) {
            if (Line.trimmed().isEmpty()) continue;
            const auto Record = QJsonDocument::fromJson(Line).array();
            QCOMPARE(Record.size(), 2);
            auto Time = Record[0].toInteger(-1);
            QVERIFY(Time >= 0 && Time >= Last);
            Last = Time;
            auto Chunk = QByteArray::fromBase64Encoding(Record[1].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            QVERIFY(Chunk);
            Buffer.append(Chunk.decoded);
            Pieces.Feed(Chunk.decoded);
            Pieces.Refresh();
        }
        QVERIFY(!Buffer.isEmpty());
        Whole.Feed(Buffer);
        Whole.Refresh();
        QCOMPARE(Whole.Caret(), Pieces.Caret());
        for (int Y = 0; Y < 28; ++Y)
            QVERIFY(Whole.Row(Y) == Pieces.Row(Y));
    }
};

QTEST_GUILESS_MAIN(VtTest)
#include "tstVt.moc"
