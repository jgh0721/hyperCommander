#pragma once

/// 모듈
#include "peerFixture.hpp"

class PeerTests final : public QObject
{
    Q_OBJECT
private slots:
    void localOnly();
    void scopeMenu();
    void noPeers();
    void otherOnly();
    void together();
    void samePath();
    void destructive();
    void lostAndBack();
    void reasons_data();
    void reasons();
    void contentService();
    void snippets();
    void dropped();
    void savedSearch();
    void filters();
    void pcSort();
    void largePages();
    void previewParts();
    void previewSource();
    void commands();
    void handover();
    void everything();
    void completionCounts_data();
    void completionCounts();
    void scopeSettings();
    void boards_data();
    void boards();
};
