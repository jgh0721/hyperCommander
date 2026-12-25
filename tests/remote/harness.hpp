#pragma once
#include "client/client.hpp"
#include "interaction/answer.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include <QSaveFile>
#include <QDebug>
#include <QThread>
namespace hc::remote::test
{
    inline bool Write(const QString &Dir, const QJsonArray &Items)
    {
        auto Section = profiles::Defaults();
        Section["items"] = Items;
        if (!profiles::Valid(Section))
            return false;
        QSaveFile F(Dir + "/HyperCommander.json");
        auto Data = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"connections", Section}}).toJson();
        return F.open(QIODevice::WriteOnly) && F.write(Data) == Data.size() && F.commit();
    }
    struct Harness
    {
        Client client_;
        int hosts_ = 0, inputs_ = 0;
        bool save_ = false, cancelOtp_ = false;
        explicit Harness(QString Config) : client_(Config) {}
        virtual ~Harness() = default;
        virtual Frame AnswerPrompt(quint64 Id, const QCborMap &M)
        {
            auto No = M.value(1).toInteger();
            auto Kind = M.value(2).toString();
            if (Kind == "host.unknown")
            {
                ++hosts_;
                return Respond(Id, {No, save_ ? Choice::Save : Choice::Once});
            }
            ++inputs_;
            if (Kind == "auth.otp")
                return Respond(Id,
                               {No, cancelOtp_ && inputs_ == 2 ? Choice::Reject : Choice::Once, Remember::Ask, "123456"});
            return Respond(Id, {No, Choice::Once, save_ ? Remember::Windows : Remember::Session, "fixture-password"});
        }
        Frame Run(Request R)
        {
            auto T = client_.Submit(R);
            while (!T.result_.isFinished())
            {
                if (auto F = T.Take())
                {
                    if (F->kind_ == Kind::Prompt)
                        client_.Send(AnswerPrompt(T.id_, F->Fields()));
                }
                else
                    QThread::msleep(3);
            }
            auto F = T.result_.result();
            if (F.kind_ == Kind::Error)
                qWarning() << "request failed" << F.Fields().value(2).toString();
            return F;
        }
        Frame Command(QString Id, QByteArray Command = "echo fixture")
        {
            return Run({"exec", Id, 0, 30000, {{1, Command}}, profiles::NewId()});
        }
        void Shutdown()
        {
            auto T = client_.Submit({"shutdown"});
            client_.Wait(T);
            QThread::msleep(180);
        }
    };
} // namespace hc::remote::test
