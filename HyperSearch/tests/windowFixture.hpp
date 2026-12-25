#pragma once

/// 모듈
#include "core/completionModel.hpp"
#include "widgets/searchWindow.hpp"
#include "runtime/hcBridge.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

hc::search::CompletionInput Example(const QString& Source);

class WindowTests : public QObject
{
    Q_OBJECT
private slots:
    void fontBinding();
    void appearanceEditing();
    void filterEditing();
    void settingsBoards_data();
    void settingsBoards();
    void settingsEditing();
    void settingsEffects();
    void settingsIntegration();
    void snippets();
    void contentModes();
    void contentBoards();
private:
    void runDaemon(bool Boards);
    void verifyTags(const QString& Pipe, const QString& Root);
    void verifyCompletion(const QString& Id, const QString& Source, int Count, const QString& Pipe = {}, const QString& Base = {});
    void verifyContent(const QString& Pipe, const QString& Root);
private slots:
    void tagMany();
    void tagPages();
    void tagCounts();
    void tagCapabilities();
    void generations();
    void retry();
    void restricted();
    void daemon();
    void editing();
    void shortcuts();
    void save();
    void resultKeys();
    void escapeReset();
    void capabilities();
    void pages();
    void menus();
    void matches();
    void volume();
    void completionKeys();
    void completionOptions();
    void completionCounts();
    void completions_data();
    void completions();
    void previews_data();
    void previews();
    void previewBehavior();
    void singleStepDoesNotWait();
    void viewerModes();
    void officePositions();
    void signedViewerRoutes();
    void docks_data();
    void docks();
    void dockDefaults();
    void dockBehavior();
    void stagePaging();
    void boards_data();
    void boards();
};

struct WindowFixture {
    QTemporaryDir dir_;
    hc::search::SearchSettings settings_{dir_.filePath("HyperSearch.json")};
    std::shared_ptr<std::atomic_int> publication_ = std::make_shared<std::atomic_int>(1);
    std::shared_ptr<std::atomic_int> reads_ = std::make_shared<std::atomic_int>();
    hc::search::HcBridge bridge_{hc::search::HcBridge::Target{dir_.path(),dir_.path(),
        [](const QString&) -> DWORD { return 0; }, [](const QString&,const QStringList&,const QString&) { return false; }}};
    hc::search::WindowServices Services(QString State = {});
};
