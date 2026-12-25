#pragma once
#include <QString>
namespace hc::remote
{
    struct IdleTimer
    {
        qint64 since_ = -1;
        bool Expired(qint64 Now, bool Busy, qint64 Limit)
        {
            if (Busy)
                since_ = -1;
            else if (since_ < 0)
                since_ = Now;
            return since_ >= 0 && Now - since_ >= Limit;
        }
    };
    int RunBroker(const QString &Config);
} // namespace hc::remote
