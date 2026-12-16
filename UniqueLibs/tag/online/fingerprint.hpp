#pragma once
#include <QString>
#include <stop_token>

namespace hc::tag::online
{
    QString Fingerprint(const QString& Path,int& Duration,std::stop_token Stop={});
}
