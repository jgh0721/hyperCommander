#pragma once

#include <QObject>

class MetaContractTests : public QObject
{
    Q_OBJECT
private slots:
    void roundTrip();
    void invalid();
    void raw();
    void abi();
};
