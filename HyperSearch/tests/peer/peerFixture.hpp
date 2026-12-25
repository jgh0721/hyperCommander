#pragma once

/// 모듈
#include "runtime/hcBridge.hpp"
#include "widgets/searchWindow.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/openReceiver.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <atomic>
#include <mutex>

namespace hc::search::test
{
    // 색인기 하나를 흉내 낸 PC. 부른 횟수를 세어 어느 PC에 물었는지 확인한다.
    struct FakePc {
        QString id_, name_;
        QList<index::SearchRow> rows_;
        int large_ = 0; // 0이 아니면 rows_ 대신 이만큼 만들어 낸다.
        QStringList drives_{"C:/","D:/","E:/"};
        std::atomic_bool online_ = true, service_ = false, content_ = true;
        std::atomic<PeerFault> fault_ = PeerFault::Offline;
        std::atomic_int calls_ = 0, pages_ = 0, delayMs_ = 0, publication_ = 1;
        std::mutex lock_;
        QStringList scopes_;
        QList<QStringList> snippets_;

        OpenIndex Open(const std::shared_ptr<FakePc>& Self) const;
        QString Uri(const QString& Path) const;
    };

    struct PeerFixture {
        PeerFixture();
        // 창을 닫은 뒤에도 작업 스레드가 가짜 PC에 묻고 있을 수 있다.
        ~PeerFixture() { QThreadPool::globalInstance()->waitForDone(); }
        QTemporaryDir dir_;
        SearchSettings settings_{dir_.filePath("HyperSearch.json")};
        std::shared_ptr<FakePc> mine_, work_, note_;
        QList<std::shared_ptr<FakePc>> registered_;
        QList<settings::OpenRequest> sent_;
        std::unique_ptr<settings::OpenReceiver> receiver_;
        std::unique_ptr<HcBridge> bridge_;
        QList<QPair<QString,QStringList>> actions_;
        QStringList opened_, folders_;
        bool viewer_ = true;
        std::atomic_int explains_ = 0;
        QStringList connected_;

        // 시안과 같은 배치. 필터 232px, 미리 보기 360px.
        WindowServices Services(bool Dark = false);
        QString All() const;
        int PeerCalls() const { return work_->calls_ + note_->calls_ + explains_; }
    };

    index::SearchRow Entry(const QString& Path, quint64 Size, const QString& Modified, bool Folder = false);
    // 결과가 다 온 뒤 화면이 그 상태를 그릴 때까지 기다린다.
    bool Settle(SearchWindow& Window, IndexSession::State State = IndexSession::State::Results);
}
