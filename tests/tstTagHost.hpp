#pragma once
#include <QObject>

class TagHostTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void admission();
    void batch();
    void art();
    void fault();
};
