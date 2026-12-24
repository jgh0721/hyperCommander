#pragma once
#include <QObject>

class ComicFindTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void fillsOneBook();
    void severalFollow();
    void states();
    void closeScores();
    void userValuesStay();
    void searchBar();
    void candidateList();
    void matchTab();
    void linksTable();
    void popupParts();
    void browserOneWork();
    void browserSeveralWorks();
    void browserReadsOnce();
    void covers();
};
