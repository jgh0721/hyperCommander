#pragma once

/// 모듈
#include "../runtime/service.hpp"

namespace hc::remote::admin
{
QString ProgramRoot();
bool Stage(const QString& Product, const QString& Copy, const QString& Version, const QString& Floor);
bool StartUpdate(const QByteArray& Peer);
int Maintenance(const QStringList& Args);
bool IsElevated();

// Switch only after the old service has stopped. Commit the rollback floor last.
template<class Stop, class Start, class Commit>
bool Switch(const QString& Previous, const QString& Next, Stop Halt, Start Boot, Commit Save)
{
    if (Previous == Next) return true;
    if (!Previous.isEmpty() && !Halt()) return false;
    if (Boot(Next) && Save(Next)) return true;
    if (Halt() && !Previous.isEmpty()) Boot(Previous);
    return false;
}
}
