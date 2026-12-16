#pragma once
#include <QObject>

class TagPerfTests final : public QObject
{
    Q_OBJECT
private slots:
    void bulk();
};
