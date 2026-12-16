#pragma once

#include <QObject>

class TagFixtureTests : public QObject
{
    Q_OBJECT
private slots:
    void diskFixtures();
    void regenerateAndInspect();
    void largeFile();
};
