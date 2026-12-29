#pragma once

#include "commonLibs/document/epub/epubArchive.hpp"
#include <QBuffer>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>

namespace hc::tests::desktop
{
    using Zip = hc::document::epub::detail::StoredZipWriter;

    inline bool writeFile(const QString& Path, const QByteArray& Bytes)
    {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && !Bytes.isEmpty() && File.write(Bytes) == Bytes.size() && File.flush();
    }

    inline QByteArray picture(const QString& Series, int Page, bool Strip = false, bool Tiny = false)
    {
        const QSize Size = Tiny ? QSize(40, 56) : Strip ? QSize(320, 2100) : QSize(440, 632);
        QImage Image(Size, QImage::Format_RGB32);
        Image.fill(QColor::fromHsv(int((qHash(Series) % 360 + Page * 33) % 360), 145, 150));
        QPainter P(&Image);
        P.setPen(Qt::white);
        QFont Font("Malgun Gothic");
        Font.setPixelSize(Tiny ? 12 : 34);
        P.setFont(Font);
        if (!Tiny) P.drawText(0, 36, Size.width(), 60, Qt::AlignCenter, Series);
        Font.setPixelSize(Tiny ? 15 : 96);
        P.setFont(Font);
        for (int Y = 0; Y < Size.height(); Y += 630)
            P.drawText(0, Y, Size.width(), qMin(Size.height(), 630), Qt::AlignCenter, QString::number(Page));
        P.end();
        QBuffer Buffer;
        if (!Buffer.open(QIODevice::WriteOnly) || !Image.save(&Buffer, "PNG")) return {};
        return Buffer.data();
    }

    inline QByteArray comic(const QString& Series, int Number, int Pages, bool Strip = false, bool Broken = false)
    {
        Zip Archive({});
        Archive.Add("ComicInfo.xml", QString("<ComicInfo><Series>%1</Series><Number>%2</Number>"
            "<PageCount>%3</PageCount><Writer>한서우</Writer><Genre>판타지</Genre><Manga>No</Manga></ComicInfo>").arg(Series).arg(Number).arg(Pages).toUtf8());
        for (int I = 1; I <= Pages; ++I) {
            const auto Data = Broken && I == 4 ? QByteArray("unreadable") : picture(Series, I, Strip);
            if (Data.isEmpty()) return {};
            Archive.Add(QString(Strip ? "ep%1.png" : "%1.png").arg(I, 3, 10, QChar('0')), Data);
        }
        const auto Directory = Archive.Offset();
        auto Bytes = Archive.Finish();
        if (Broken) Bytes.truncate(Directory); // 로컬 헤더는 남고 중앙 디렉터리와 4번째 그림이 손상됨
        return Bytes;
    }

    inline bool batch(const QString& Directory, int Count)
    {
        const auto Page = picture("검사", 1, false, true);
        if (Page.isEmpty() || !QDir().mkpath(Directory)) return false;
        for (int I = 1; I <= Count; ++I) {
            Zip Archive({});
            const auto Title = QString("검사%1권본").arg(I, 4, 10, QChar('0'));
            Archive.Add("ComicInfo.xml", QString("<ComicInfo><Series>%1</Series><Number>1</Number></ComicInfo>").arg(Title).toUtf8());
            Archive.Add("001.png", Page);
            if (!writeFile(Directory + "/" + Title + ".cbz", Archive.Finish())) return false;
        }
        return true;
    }

    inline QByteArray epub()
    {
        Zip Archive({});
        Archive.Add("mimetype", "application/epub+zip");
        Archive.Add("META-INF/container.xml", R"(<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="OPS/book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");
        // sian/src/data.mjs 의 EPUB. VM은 시안 파일 없이도 같은 책을 만든다.
        const QString Text = QStringLiteral(R"hc(<p>비가 그친 골목에는 물 고인 자리마다 간판 불빛이 하나씩 떠 있었다. 정우는 그 불빛을 밟지 않으려고 보폭을 이리저리 바꾸며 걸었다. 골목 끝, 늘 셔터가 내려져 있던 집에 처음으로 불이 켜져 있었다.</p>
<p>문 위에는 이름 대신 작은 등 하나가 걸려 있었다. 유리문 안쪽으로 책이 천장까지 쌓여 있었고, 그 사이로 난 길은 한 사람이 겨우 지나갈 만했다.</p>
<p>“들어와요. 젖은 신발은 거기 두고.”</p>
<p>목소리는 책 더미 너머에서 들렸다. 정우는 대답할 말을 찾지 못한 채 신발을 벗었다. 마룻바닥은 생각보다 따뜻했다.</p>
<p>주인은 돋보기를 이마에 올린 할머니였다. 무릎에는 표지가 떨어진 책이 놓여 있었고, 손끝에는 풀이 하얗게 말라붙어 있었다.</p>
<p>“찾는 책이 있어서 온 얼굴은 아니네.”</p>
<p>“불이 켜져 있어서요.”</p>
<p>할머니는 그 대답이 마음에 든다는 듯 고개를 끄덕였다. 그러고는 옆에 있던 의자를 발로 슬쩍 밀어 주었다.</p>
<p>“그럼 등 값은 해야지. 이 책 좀 잡고 있어요. 풀이 마를 때까지만.”</p>
<p>정우는 책을 두 손으로 눌러 잡았다. 종이에서 오래된 나무 냄새가 났다. 밖에서는 처마에 남은 빗물이 한 방울씩 떨어졌고, 두 사람은 한동안 아무 말도 하지 않았다.</p>
<p>풀이 다 말랐을 때는 열 시가 넘어 있었다. 할머니는 책을 받아 들고 첫 장을 넘겨 보더니, 빈 면지에 연필로 오늘 날짜를 적었다.</p>
<p>“<mark>고친 날을 적어 두면, 다음 사람이 이 책이 한 번 살아났다는 걸 알지.</mark>”</p>
<p>정우는 그 글씨를 한참 들여다보았다. 날짜 위에는 다른 사람의 글씨로 적힌 날짜가 두 개 더 있었다. 하나는 사십 년 전이었다.</p>
<p>돌아가는 길에 정우는 골목을 세 번 돌아보았다. 세 번째에도 등은 켜져 있었다. 물 고인 자리는 어느새 다 말라 있었다.</p>
<p>다음 날 저녁, 정우는 일부러 먼 길로 돌아 골목에 들어섰다. 불이 꺼져 있으면 그냥 지나갈 생각이었다. 그러나 등은 어제와 같은 자리에서 어제와 같은 빛으로 켜져 있었다.</p>
<p>“신발은 거기.”</p>
<p>할머니는 고개도 들지 않고 말했다. 정우는 어제 앉았던 의자가 어제 자리에 그대로 있는 것을 보았다. 의자 위에는 새 방석이 하나 놓여 있었다.</p>
<p>“오늘은 무슨 책이에요?”</p>
<p>“오늘은 지도책. 바다가 세 장이나 떨어져 나갔어. 바다 없이는 배가 못 다니니까, 바다부터 붙여야지.”</p>
<p>정우는 낱장이 된 바다를 번호 순서대로 늘어놓았다. 푸른 잉크는 가장자리로 갈수록 옅어졌고, 섬 이름은 돋보기를 대야 겨우 읽혔다. 할머니는 붓 끝에 풀을 조금 묻혀 정우에게 건넸다.</p>
<p>“가운데부터 바깥으로. 급하면 주름이 져.”</p>
<p>첫 번째 바다는 조금 비뚤게 붙었다. 두 번째 바다는 반듯했다. 세 번째 바다를 붙일 때 정우는 숨을 참고 있었다는 걸 나중에야 알았다.</p>
<p>“됐다. 이제 배가 지나가겠네.”</p>)hc");
        const QStringList Chapters{"등 값", "종이 바다", "다시 골목으로"};
        QString Manifest, Spine, Links;
        for (int I = 0; I < Chapters.size(); ++I) {
            const auto Id = QString("c%1").arg(I + 1);
            Manifest += QString(R"(<item id="%1" href="%1.xhtml" media-type="application/xhtml+xml"/>)").arg(Id);
            Spine += QString(R"(<itemref idref="%1"/>)").arg(Id);
            Links += QString(R"(<li><a href="%1.xhtml">%2</a></li>)").arg(Id, Chapters[I]);
            Archive.Add("OPS/" + Id + ".xhtml", QString(R"(<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="ko">
<head><title>%1</title></head><body><h2>%1</h2>%2</body></html>)").arg(Chapters[I], Text).toUtf8());
        }
        Archive.Add("OPS/book.opf", QString(R"(<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">urn:book:alley</dc:identifier>
<dc:title>골목 끝 책방</dc:title><dc:creator>이도윤</dc:creator><dc:language>ko</dc:language>
<meta property="dcterms:modified">2026-01-01T00:00:00Z</meta></metadata>
<manifest><item id="i" href="cover.png" media-type="image/png" properties="cover-image"/>
<item id="n" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>%1</manifest>
<spine>%2</spine></package>)").arg(Manifest, Spine).toUtf8());
        Archive.Add("OPS/cover.png", picture("골목 끝 책방", 1));
        Archive.Add("OPS/nav.xhtml", QString(R"(<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>차례</title></head><body><nav epub:type="toc"><ol>%1</ol></nav></body></html>)").arg(Links).toUtf8());
        return Archive.Finish();
    }

    inline bool samples(const QString& Root, const QString& Test)
    {
        const QString Dir = Root + "/books/";
        if (!QDir().mkpath(Dir)) return false;
        if (Test == "performance") return batch(Dir, 2000);
        for (int I = 1; I <= 3; ++I)
            if (!writeFile(Dir + QString("달빛 식당 %1권.cbz").arg(I), comic("달빛 식당", I, 16))) return false;
        if (Test == "firstRun") return writeFile(Root + "/new.cbz", comic("신간", 1, 4));
        if (Test == "trouble") {
            if (!QDir().mkpath(Dir + "before") || !writeFile(Dir + "before/여행.cbz", comic("여행", 1, 8))) return false;
            if (!writeFile(Dir + "손상.cbz", comic("손상", 1, 6, false, true))) return false;
            const auto Tool = qEnvironmentVariable("HC_BOOK_7Z");
            if (Tool.isEmpty()) { qInfo() << "Optional encrypted ZIP needs HC_BOOK_7Z"; return true; }
            if (!QFileInfo(Tool).isAbsolute() || !writeFile(Root + "/001.png", picture("잠금", 1))) return false;
            QProcess Writer;
            Writer.setWorkingDirectory(Root);
            Writer.start(Tool, {"a", "-tzip", "-p314159", "books/잠금.cbz", "001.png"});
            return Writer.waitForFinished(5000) && Writer.exitStatus() == QProcess::NormalExit && Writer.exitCode() == 0;
        }
        if (!writeFile(Dir + "퇴근길 고양이.cbz", comic("퇴근길 고양이", 1, 6, true))) return false;
        if (Test == "readFormats" || Test == "epubShots" || Test == "keys") {
            if (!writeFile(Dir + "골목 끝 책방.epub", epub())) return false;
            QPdfWriter Writer(Dir + "처음 배우는 네트워크.pdf");
            Writer.setTitle("처음 배우는 네트워크");
            Writer.setResolution(96);
            QPainter P(&Writer);
            if (!P.isActive()) return false;
            P.setFont(QFont("Malgun Gothic", 32));
            for (int I = 1; I <= 8; ++I) {
                if (I > 1 && !Writer.newPage()) return false;
                P.drawText(Writer.width() / 6, Writer.height() / 2, QString("네트워크 %1").arg(I));
            }
            if (!P.end()) return false;
        }
        return true;
    }
}
