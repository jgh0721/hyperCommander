#pragma once
#include <QObject>
class TagHeifTests : public QObject
{
    Q_OBJECT
private slots:
    void readMetadata();
    void replacementPolicy();
};
