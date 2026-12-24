#pragma once
#include <QObject>
class TagOnlineTests final : public QObject
{
    Q_OBJECT
private slots:
    void policy();
    void fingerprint();
    void lyrics();
    void appKeys();
    void music();
    void video();
    void comics();
    void cache();
    void retry();
    void redirect();
    void cancelled();
};
