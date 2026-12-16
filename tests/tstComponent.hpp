#pragma once
#include <QObject>

class ComponentTests : public QObject
{
    Q_OBJECT
private slots:
    void lockedCatalog();
    void install();
    void reject();
};
