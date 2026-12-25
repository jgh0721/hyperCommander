#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"
#include "UniqueLibs/remote/peer/receiver.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCborArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <mutex>

namespace hc::remote::test
{
// 탐색기 트리의 상대 PC. 임시 폴더의 C 와 D 를 드라이브 C: 와 D: 처럼 보이게 하고, 받은 요청을 tree.log 에 적는다.
struct TreeServer
{
    QString id_, dir_, config_;
    std::mutex mutex_;

    static bool Write(const QString& Name, const QByteArray& Bytes)
    {
        QDir().mkpath(QFileInfo(Name).path());
        QFile File(Name);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    }

    // Board 는 시안의 그림에 있는 항목만 둔다.
    bool Fill(bool Board) const
    {
        const auto Work = dir_ + QStringLiteral("/D/프로젝트/납품/");
        bool Good = Write(Work + QStringLiteral("변경 이력.md"), QStringLiteral(
            "# 납품 변경 이력\r\n\r\n## 2026-12-24\r\n\r\n- 도면 3장을 새 규격으로 교체\r\n- 견적서의 부품 단가를 갱신\r\n- 시험 영상을 다시 촬영\r\n\r\n"
            "## 2026-12-22\r\n\r\n- 도면 폴더를 정리하고 이전 판은 `원본`으로 이동\r\n- 회의에서 정한 납품 일정 반영\r\n\r\n"
            "| 항목 | 담당 | 상태 |\r\n|---|---|---|\r\n| 도면 | 설계 | 완료 |\r\n| 견적서 | 영업 | 확인 중 |\r\n| 시험 영상 | 품질 | 완료 |\r\n").toUtf8());
        for (const auto* Name : {"견적서.xlsx", "회의록.docx", "도면/도면 1.md", "사진/사진 1.md", "원본/원본 1.md"}) Good &= Write(Work + QString::fromUtf8(Name), "text\r\n");
        Good &= Write(Work + QStringLiteral("운영 기록.log"), "2026-12-24 10:00:00 납품 기록 TODO\r\n");
        Good &= Write(dir_ + QStringLiteral("/D/백업/지난 백업.md"), "backup\r\n") && Write(dir_ + "/C/slow/a.md", "slow\r\n");
        if (Board || !Good) return Good;
        const auto Odd = dir_ + QStringLiteral("/D/이름 시험/100% #1 폴더/");
        Good &= Write(Odd + QStringLiteral("문서 #%20.md"), "odd\r\n") && Write(dir_ + QStringLiteral("/D/많은 파일/하위/바늘 견적.md"), "needle\r\n");
        for (int I = 0; I < 1200; ++I) Good &= Write(dir_ + QStringLiteral("/D/많은 파일/파일 %1.md").arg(I), "needle\r\n");
        Good &= Write(dir_ + QStringLiteral("/D/작업/.multiroot/hypereditor.json"), R"({"schema":1,"savedAt":"2026-12-24T10:20:30Z","documents":[]})")
            && Write(dir_ + QStringLiteral("/D/작업/안/깊은 곳/노트.md"), "note\r\n") && Write(dir_ + "/outside.md", "secret needle\r\n");
        return Good;
    }

    void Note(const QString& Line)
    {
        std::lock_guard Guard(mutex_);
        QFile Log(config_ + "/tree.log");
        if (Log.open(QIODevice::WriteOnly | QIODevice::Append)) Log.write(Line.toUtf8() + '\n');
    }

    QString Shown(QChar Drive) const { return QStringLiteral("hc://%1/%2:").arg(id_, Drive); }

    QCborValue In(const QCborValue& Value) const
    {
        if (Value.isString()) {
            for (const auto Drive : {QChar('C'), QChar('D')})
                if (const auto Text = Value.toString(); Text.startsWith(Shown(Drive)))
                    return Uri(*Parse("hc://" + id_ + "/" + dir_ + "/" + Drive)) + Text.mid(Shown(Drive).size());
        } else if (Value.isMap()) {
            QCborMap Result;
            for (const auto& [Key, Each] : Value.toMap()) Result.insert(Key, In(Each));
            return Result;
        }
        return Value;
    }

    QCborMap Out(QCborMap Fields) const
    {
        const auto Name = [&](QCborMap Row) {
            for (const auto Drive : {QChar('C'), QChar('D')})
                if (Row.value(12).toString().compare(dir_ + "/" + Drive, Qt::CaseInsensitive) == 0) {
                    Row.insert(1, QString(Drive + QString(":")).toUtf8());
                    Row.insert(12, Drive + QString(":/"));
                }
            return Row;
        };
        // 드라이브 목록만 배열로 온다. 폴더 안의 줄은 한 덩어리 바이트이고 고칠 것이 없다.
        if (Fields.value(1) == "fs.list" && Fields.value(2).isArray()) {
            QCborArray Rows;
            for (const auto& Row : Fields.value(2).toArray()) Rows.append(Name(Row.toMap()));
            Fields.insert(2, Rows);
        } else if (Fields.value(2).isMap()) Fields.insert(2, Name(Fields.value(2).toMap()));
        return Fields;
    }

    Frame Enter(const Frame& Message, bool Record)
    {
        const auto Fields = Message.Fields();
        if (const auto R = Request::Parse(Fields); R && Record) {
            const auto At = QString::fromUtf8(QByteArray::fromPercentEncoding(R->args_.value(1).isString() ? R->args_.value(1).toString().toLatin1() : QByteArray()));
            auto Line = R->op_ + '\t' + At;
            if (R->op_ == "fs.find") Line += '\t' + R->args_.value(2).toString() + '\t' + R->args_.value(3).toString();
            Note(Line);
        }
        auto Result = Message;
        Result.body_ = Encode(In(Fields).toMap());
        return Result;
    }

    void Attach(peer::Options& O)
    {
        O.execute_ = [this, Previous = O.execute_](const peer::Principal& Who, const QString& Channel, const Frame& Message, std::stop_token Stop, const peer::Options::Publish& Emit) {
            const auto Next = Enter(Message, true);
            if (const auto R = Request::Parse(Message.Fields()); R && R->op_ == "fs.list" && R->args_.value(1).toString() == Shown('C') + "/slow")
                while (QFileInfo::exists(config_ + "/tree.slow") && !Stop.stop_requested()) Sleep(20);
            auto Answer = Previous(Who, Channel, Next, Stop, [&](QCborMap Event) { return Emit(Out(std::move(Event))); });
            if (const auto R = Request::Parse(Message.Fields()); R && R->op_ == "fs.find")
                Note(QStringLiteral("found\t%1\t%2\t%3").arg(R->args_.value(3).toString()).arg(int(Answer.kind_)).arg(Stop.stop_requested()));
            if (Answer.kind_ == Kind::Response) Answer.body_ = Encode(Out(Answer.Fields()));
            return Answer;
        };
        if (O.defer_) O.defer_ = [this, Previous = O.defer_](const peer::Principal& Who, const Frame& Message, std::stop_token Stop, peer::Options::Publish Emit, peer::Options::Finish Done) {
            const auto R = Request::Parse(Message.Fields());
            const bool Watch = R && R->op_ == "fs.watch";
            // 감시를 그만둔 때도 적어야 접은 폴더의 감시가 남았는지 알 수 있다.
            if (Watch) Done = [this, Done, Uri = QString::fromUtf8(QByteArray::fromPercentEncoding(R->args_.value(1).toString().toLatin1()))](Frame Reply) { Note("unwatch\t" + Uri); return Done(std::move(Reply)); };
            return Previous(Who, Enter(Message, Watch), Stop, std::move(Emit), std::move(Done));
        };
        O.connected_ = [this, Previous = O.connected_](const peer::Principal& Who, const QString& From, bool New) {
            Note("connect\t");
            if (Previous) Previous(Who, From, New);
        };
    }

    // 화면 쪽 프로그램을 돌리면서 그쪽이 남긴 tree.cmd 의 말을 실행한다.
    int Run(const QStringList& Arguments, const std::function<bool(const QString&)>& Handle)
    {
        const auto Folder = qEnvironmentVariable("HC_H2_MATRIX");
        const auto Once = [&](int Scale, const QString& Theme) {
            for (const auto* Name : {"/tree.log", "/tree.cmd", "/tree.slow"}) QFile::remove(config_ + Name);
            QProcess Screen;
            Screen.setProcessChannelMode(QProcess::ForwardedChannels);
            auto Environment = QProcessEnvironment::systemEnvironment();
            // The document window must not take the Python of the other PC for its own.
            Environment.insert("HC_RST_RUNTIME_DIR", config_ + "/no-python");
            if (!Folder.isEmpty()) {
                Environment.insert("QT_SCALE_FACTOR", QString::number(Scale / 100.));
                Environment.insert("HC_H1_THEME", Theme);
                Environment.insert("HC_T1_SHOTS", Folder + QStringLiteral("/%1-") + Theme + QStringLiteral("-%1.png").arg(Scale));
            }
            Screen.setProcessEnvironment(Environment);
            // 편집기와 같은 자격으로 중개자에 붙는다.
            Screen.start(QCoreApplication::applicationDirPath() + "/hc_remote_editor_tests.exe", Arguments);
            QDeadlineTimer Limit(150000);
            while (!Screen.waitForFinished(30)) {
                if (Screen.state() == QProcess::NotRunning) break;
                if (Limit.hasExpired()) { qWarning() << "tree screen timed out"; Screen.kill(); Screen.waitForFinished(3000); return false; }
                QFile Command(config_ + "/tree.cmd");
                if (!Command.exists()) continue;
                if (!Command.open(QIODevice::ReadOnly)) continue;
                const auto Word = QString::fromUtf8(Command.readAll()).trimmed();
                Command.close();
                if (!Word.isEmpty() && !Handle(Word)) { qWarning() << "tree command failed" << Word; Screen.kill(); Screen.waitForFinished(3000); return false; }
                if (!Word.isEmpty()) Command.remove();
            }
            return Screen.exitStatus() == QProcess::NormalExit && Screen.exitCode() == 0;
        };
        if (Folder.isEmpty()) return Once(100, "light") ? 0 : 1;
        const auto Only = qEnvironmentVariable("HC_H2_ONLY");
        for (const auto Scale : {100, 125, 150, 200}) for (const auto* Theme : {"light", "dark"})
            if ((Only.isEmpty() || Only == QString("%1-%2").arg(Theme).arg(Scale)) && !Once(Scale, Theme)) return 1;
        return 0;
    }
};
}
