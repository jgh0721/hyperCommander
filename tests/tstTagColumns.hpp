#pragma once
#include <QObject>

class TagColumnsTests : public QObject
{
    Q_OBJECT
private slots:
    void catalog();
    void mixed();
    void snapshot();
};
