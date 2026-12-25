#pragma once
#include <QProcess>
#include <QCoreApplication>
namespace hc::remote::test
{
    struct Server
    {
        QProcess process_;
        int port_ = 0;
        QByteArray events_, pin_;
        // Keep one host key across restarts.
        QString key_;
        bool Start(QString Mode = "password", int Port = 0, int Target = 0, int Delay = 0)
        {
            auto Root = QCoreApplication::applicationDirPath();
            auto Env = QProcessEnvironment::systemEnvironment();
            Env.insert("PATH", Root + "/Libs;" + Env.value("PATH"));
            if (!key_.isEmpty()) Env.insert("HC_LOOPBACK_KEY", key_);
            process_.setProcessEnvironment(Env);
            process_.start(Root + "/hc_remote_loopback.exe",
                           {Mode, QString::number(Port), QString::number(Target), QString::number(Delay)});
            if (!process_.waitForStarted(5000) || !process_.waitForReadyRead(5000))
                return false;
            port_ = process_.readLine().trimmed().toInt();
            if (!process_.canReadLine() && !process_.waitForReadyRead(3000))
                return false;
            pin_ = process_.readLine().trimmed();
            return port_ > 0 && pin_.startsWith("SHA256:");
        }
        int Count(QByteArray Name)
        {
            if (process_.state() != QProcess::NotRunning)
                process_.waitForReadyRead(50);
            events_ += process_.readAllStandardOutput();
            return int(events_.replace("\r", "").split('\n').count(Name));
        }
        ~Server() { Stop(); }
        void Stop()
        {
            if (process_.state() != QProcess::NotRunning)
            {
                process_.kill();
                process_.waitForFinished(3000);
            }
        }
    };
} // namespace hc::remote::test
