#include "stdafx.h"
#include "pluginHost/remote/broker.hpp"
#include <QCoreApplication>
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    if (argc != 3 || App.arguments()[1] != "--remote-broker")
        return 2;
    return hc::remote::RunBroker(App.arguments()[2]);
}
