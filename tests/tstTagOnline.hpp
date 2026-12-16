#pragma once
#include <QObject>
class TagOnlineTests final : public QObject
{
    Q_OBJECT
private slots:
    void policy();
    void music();
    void video();
    void cache();
    void retry();
    void redirect();
    void cancelled();
};
