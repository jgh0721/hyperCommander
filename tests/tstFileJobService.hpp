#pragma once
#include <QObject>

class FileJobServiceTests : public QObject
{
    Q_OBJECT
private slots:
    void lifetime();
    void headless();
    void playback();
};
