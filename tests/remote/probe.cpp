#include "stdafx.h"
#include "harness.hpp"
#include "suite.hpp"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <qt_windows.h>
#include <cstdio>

using namespace hc::remote;
namespace
{
    struct Probe : test::Harness
    {
        using Harness::Harness;
        Frame AnswerPrompt(quint64 Id, const QCborMap &M) override
        {
            auto Kind = M.value(2).toString();
            auto No = M.value(1).toInteger();
            auto Input = GetStdHandle(STD_INPUT_HANDLE);
            DWORD Mode = 0;
            bool Console = GetConsoleMode(Input, &Mode);
            if (Console && !SetConsoleMode(Input, Mode & ~ENABLE_ECHO_INPUT))
                return Respond(Id, {No});
            fprintf(stderr, "%s %s:%lld %s\n", Kind.toLatin1().constData(), M.value(4).toString().toUtf8().constData(),
                    M.value(9).toInteger(), M.value(6).toString().toUtf8().constData());
            if (Kind == "host.unknown")
                fprintf(stderr, "Enter the independently verified SHA256 fingerprint to connect once.\n");
            fflush(stderr);
            char Buffer[8195]{};
            bool Read = fgets(Buffer, sizeof Buffer, stdin) != nullptr;
            if (Console)
                SetConsoleMode(Input, Mode);
            QByteArrayView Line(Buffer, qsizetype(strcspn(Buffer, "\r\n")));
            Answer A{No};
            if (Read && !Line.isEmpty() && Line.size() <= MaxSecret)
            {
                if (Kind == "host.unknown")
                {
                    if (Line == M.value(6).toString().toLatin1())
                        A.choice_ = Choice::Once;
                }
                else
                {
                    A.choice_ = Choice::Once;
                    if (Kind == "auth.required" || Kind == "auth.passphrase")
                        A.remember_ = Remember::Session;
                    A.secret_ = Line;
                }
            }
            auto Reply = Respond(Id, A);
            SecureZeroMemory(Buffer, sizeof Buffer);
            return Reply;
        }
    };
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    auto Args = App.arguments();
    if (argc == 2 && Args[1] == "--live")
        return test::Live();
    if (argc == 3 && Args[1] == "--loopback")
        return test::LoopBench(Args[2].toInt());
    if (argc != 6 && argc != 7)
    {
        fprintf(stderr, "hc_remote_probe HOST PORT USER agent|password|keyboardInteractive|key COMMAND [KEYFILE]\n");
        return 2;
    }
    QTemporaryDir Temp;
    if (!Temp.isValid())
        return 2;
    auto I = profiles::NewItem("probe", Args[1], Args[3]);
    I["port"] = Args[2].toInt();
    QJsonObject Auth{{"kind", Args[4]}};
    if (Args[4] == "key" && argc == 7)
        Auth["path"] = Args[6];
    I["auth"] = QJsonArray{Auth};
    const bool Suite = Args[5].startsWith("suite:/");
    auto Second = profiles::Clone(I);
    if (!test::Write(Temp.path(), Suite ? QJsonArray{I, Second} : QJsonArray{I}))
        return 2;
    setvbuf(stdin, nullptr, _IONBF, 0);
    Probe P(Temp.path());
    auto Id = I["id"].toString();
    auto F = P.Run({"open", Id});
    if (F.kind_ == Kind::Response)
    {
        fprintf(stderr, "%s\n", F.Fields().value(1).toString().toLatin1().constData());
        if (Suite)
        {
            auto Status = test::RunSuite(P, Id, Second["id"].toString(), Args[5].mid(6), false);
            P.Shutdown();
            return Status;
        }
        if (Args[5].startsWith("transfer:/"))
        {
            auto Status = test::Transfer(P, Id, Args[5].mid(9), 1024);
            P.Shutdown();
            return Status;
        }
        F = P.Command(Id, Args[5].toUtf8());
    }
    P.Shutdown();
    if (F.kind_ != Kind::Response)
    {
        fprintf(stderr, "%s\n", F.Fields().value(2).toString().toLatin1().constData());
        return 1;
    }
    auto Output = F.Fields().value(1).toByteArray();
    fwrite(Output.constData(), 1, Output.size(), stdout);
    return int(F.Fields().value(2).toInteger(-1));
}
