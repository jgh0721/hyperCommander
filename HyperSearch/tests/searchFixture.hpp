#pragma once

/// 모듈
#include "core/completionModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

class SearchTests : public QObject
{
    Q_OBJECT
private slots:
    void syntax_data();
    void syntax();
    void limits();
    void media();
    void content();
    void typing();
    void completions_data();
    void completions();
    void countPlan();
    void midToken();
    void pages_data();
    void pages();
    void cursor();
    void facets();
    void scale();
    void history();
    void scopes();
    void settings();
    void recovery();
    void refine();
    void combined();
};

hc::search::CompletionInput Example(const QString& Source);
