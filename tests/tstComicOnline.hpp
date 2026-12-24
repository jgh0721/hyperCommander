#pragma once
#include <QObject>

class ComicOnlineTests : public QObject
{
    Q_OBJECT
private slots:
    void shopTitles_data();
    void shopTitles();
    void people_data();
    void people();
    void values();
    void kmasReply();
    void yes24Reply();
    void works();
    void scores_data();
    void scores();
    void certain();
    void ridiWork();
    void ridiSearch();
    void ridiOther();
};
