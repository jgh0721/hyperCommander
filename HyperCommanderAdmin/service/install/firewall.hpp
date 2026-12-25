#pragma once

/// 모듈
#include "rules.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <qt_windows.h>

namespace hc::remote::admin
{
// Only the installed listener and its exact port are allowed. Windows
// elevation is requested once, even when replacing the previous scope.
inline int Firewall(const QStringList& Args)
{
    bool Ok = false;
    auto Port = Args[2].toUShort(&Ok);
    if (!Ok || (Args[3] != "0" && Args[3] != "1")) return ERROR_INVALID_PARAMETER;
    wchar_t Path[MAX_PATH]{};
    auto Count = GetSystemDirectoryW(Path, MAX_PATH);
    if (!Count || Count >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    auto Exe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/hc-plugin-host-x64.exe");
    auto Ui = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/HyperCommander.exe");
    auto Run = [&](const QString& Program, const QString& Verb, const QStringList& Options) {
        QProcess P;
        P.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* Creation) {
            Creation->flags |= CREATE_NO_WINDOW;
        });
        P.start(QString::fromWCharArray(Path) + "/netsh.exe",
            QStringList{"advfirewall", "firewall", Verb, "rule", "name=HyperCommander Peer", "dir=in", "program=" + Program} + Options);
        if (!P.waitForStarted(5000) || !P.waitForFinished(15000) || P.exitStatus() != QProcess::NormalExit) return -1;
        return P.exitCode();
    };
    int Removed = Run(Exe, "delete", {});
    int Discovery = Run(Ui, "delete", {});
    if (Removed < 0 || Discovery < 0 || RulesPresent(0, false).value_or(true)) return ERROR_GEN_FAILURE;
    if (!Port) return 0;
    if (Args[3] == "1" && Run(Ui, "add", {"action=allow", "enable=yes", "protocol=UDP",
        "localport=" + QString::number(Port), "remoteip=localsubnet"}) != 0) return ERROR_GEN_FAILURE;
    auto Added = Run(Exe, "add", {"action=allow", "enable=yes", "protocol=TCP", "localport=" + QString::number(Port),
        Args[3] == "1" ? "remoteip=any" : "remoteip=localsubnet"});
    if (Added) Run(Ui, "delete", {});
    return Added == 0 ? 0 : ERROR_GEN_FAILURE;
}
}
