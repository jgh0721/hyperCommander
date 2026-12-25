#pragma once
#include "UniqueLibs/remote/shellSession.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>
#include <algorithm>
#include <cstdio>
namespace hc::remote::test
{
    template <class Done> bool until(Done Check, int Ms = 15000)
    {
        QTimer Tick;
        Tick.start(10);
        for (QDeadlineTimer End(Ms); !Check();)
        {
            if (End.hasExpired())
                return false;
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
        }
        return true;
    }
    struct Screen
    {
        ShellSession shell_;
        QByteArray output_, failed_;
        bool opened_ = false, ended_ = false, lost_ = false, hold_ = false;
        qint64 held_ = 0;
        std::optional<int> code_;
        Screen(std::shared_ptr<Client> C, QString Id, QSize Grid = {80, 24}, QString Folder = {}, QString Kind = {}) : shell_(C, Id)
        {
            QObject::connect(&shell_, &ShellSession::Opened, [this] { opened_ = true; });
            QObject::connect(&shell_, &ShellSession::Failed, [this](QString Code) { failed_ = Code.toLatin1(); });
            QObject::connect(&shell_, &ShellSession::Ended, [this](bool Lost, std::optional<int> Code) {
                ended_ = true;
                lost_ = Lost;
                code_ = Code;
            });
            QObject::connect(&shell_, &ShellSession::Output, [this](QByteArray Bytes) {
                output_ += Bytes;
                if (hold_)
                    held_ += Bytes.size();
                else
                    shell_.Applied(Bytes.size());
            });
            shell_.Open(Grid, Folder, Kind);
        }
        bool Ready(QByteArray Text = "ready ")
        {
            return until([&] { return (opened_ && output_.contains(Text)) || !failed_.isEmpty(); }) && opened_;
        }
        bool Shows(QByteArray Text) { return until([&] { return output_.contains(Text); }); }
        // Milliseconds until one key comes back.
        double Echo()
        {
            const auto Size = output_.size();
            QElapsedTimer Clock;
            Clock.start();
            shell_.Send("k");
            until([&] { return output_.size() > Size; });
            return Clock.nsecsElapsed() / 1e6;
        }
    };
    inline void print(const char *Name, QList<double> Times)
    {
        std::ranges::sort(Times);
        printf("%s: %lld keys, median %.1f ms, 95%% %.1f ms, max %.1f ms\n", Name, qint64(Times.size()), Times[Times.size() / 2],
               Times[Times.size() * 95 / 100], Times.last());
        fflush(stdout);
    }
} // namespace hc::remote::test
