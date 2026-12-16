#pragma once
#include <QObject>

class TagCoreTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void fixtures_data();
    void fixtures();
    void dngPrimary();
    void boundaries();
    void mutations();
    void largeFile();
    void cleanupTestCase();
};
