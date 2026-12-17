#pragma once
#include <QObject>

class ComponentTests : public QObject
{
    Q_OBJECT
private slots:
    void bundled();
    void tampering_data();
    void tampering();
};
