#pragma once

/// 고유 라이브러리
#include "UniqueLibs/jobs/fileJobService.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCborMap>
#include <QObject>

namespace hc::remote::panel
{
    // 다른 PC가 실행할 작업 하나. 모든 경로는 같은 PC의 hc:// 위치다.
    struct PeerWork
    {
        QString pc_, op_;
        std::vector<storage::EntrySnapshot> sources_;
        std::shared_ptr<storage::ISelectionManifest> selection_;
        std::optional<storage::Locator> destination_;
        // 형식은 job.submit 본문의 6번부터(G1).
        QCborMap options_;
        bool createParents_ = false;
        // 읽기 전용 파일을 어떻게 할지 이미 고른 경우 같은 질문에 대신 답한다.
        std::optional<operations::InteractionChoice> readOnly_;
        // 미리 받은 비밀번호는 그 PC의 첫 질문에 한 번만 답하고 지운다. 작업 본문이나 파일에는 넣지 않는다.
        std::shared_ptr<storage::Password> password_;
        operations::JobMetadata metadata_;
        // 이름 편집 칸과 스크립트가 자기 작업의 끝을 이 값으로 찾는다.
        std::string correlationId_;
        bool deferred_ = false, foreground_ = true;

        // 원본과 대상이 모두 같은 PC에 있고 그 PC가 혼자 끝낼 수 있을 때만 값이 있다.
        static std::optional<PeerWork> Of(const operations::FileOperationRequest &Request);
    };

    // 다른 PC가 실행하는 작업을 이 PC의 파일 작업 관리자에 잇는다. 연결이 끊기거나 HC를 닫아도
    // 그 PC의 작업은 계속되므로, 작업 번호를 설정 폴더에 적어 두고 다시 연결되면 이어서 본다.
    class PeerJobs final : public QObject
    {
      public:
        // 창이 여러 개여도 한 작업을 한 번만 따라간다.
        static std::shared_ptr<PeerJobs> Acquire(std::shared_ptr<operations::FileJobService> Service);
        PeerJobs(std::shared_ptr<operations::FileJobService> Service, QString Directory);
        ~PeerJobs() override;
        storage::Result<operations::JobHandle> Submit(PeerWork Work);
        // 이 PC의 창을 닫아도 다른 PC에서 계속되는 작업인지.
        bool Continues(const std::string &Id) const;
        // 사용자가 직접 고른 항목의 이름인지. 고른 폴더 안의 항목이거나 알 수 없으면 false.
        bool Chosen(const std::string &Id, const QString &Name) const;
        void Stop();

      private:
        class Tracker;
        void linkChanged(const QString &Pc);
        void restore();
        std::shared_ptr<operations::FileJobService> service_;
        QString directory_;
        std::vector<std::shared_ptr<Tracker>> trackers_;
    };
} // namespace hc::remote::panel
