#include "stdafx.h"

/// 모듈
#include "pluginHost/remote/loader/loader.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>

int main(int Count, char** Arguments)
{
    QCoreApplication App(Count, Arguments);
    const auto Mode = App.arguments().value(1);
    if (Mode != "allow" && Mode != "deny") return 2;
    return (hc::remote::LoadEngine() != nullptr) == (Mode == "allow") ? 0 : 1;
}
