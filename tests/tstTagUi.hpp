#pragma once
#include <QObject>
class TagUiTests final : public QObject
{
    Q_OBJECT
private slots:
    void fields();
    void pendingLyrics();
    void multiple();
};
